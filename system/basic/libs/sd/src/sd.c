#include <sd/sd.h>
#include <sd/partition.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EXT2_MIN_BLOCK_SIZE 1024
#define EXT2_MAX_BLOCK_SIZE 4096
#define EXT2_DEFAULT_BLOCK_SIZE EXT2_MIN_BLOCK_SIZE
#define BUF_BLOCK_SIZE 1024

/* Page-granular sector cache: one 4KB allocation covers 8 sectors, with
 * a per-sector valid mask so a fill never reads beyond the caller's
 * request (no speculative readahead). Aging/eviction works per page,
 * not per 1024-slot block, so one hot sector no longer pins 512KB. */
#define SD_BUF_PAGE_SECTORS 8U
#define SD_BUF_PAGE_SIZE (SD_BUF_PAGE_SECTORS * SECTOR_SIZE)
/* Uncached runs at least this large stream straight to/from the caller
 * buffer without populating the cache, so bulk data IO cannot evict
 * hot filesystem metadata (same discipline as the bsp page caches). */
#define SD_BUF_STREAM_SECTORS 32U

static partition_t _partition;
static uint32_t _ext2_block_size = EXT2_DEFAULT_BLOCK_SIZE;

typedef struct {
    uint8_t* data; /* SD_BUF_PAGE_SIZE, NULL until first touch */
    uint8_t valid; /* bit i: sector i of the page holds device truth */
    uint32_t counter; //for mark free priority
} sector_buf_page_t;

typedef struct {
    sector_buf_page_t* pages; /* BUF_BLOCK_SIZE page slots, lazy */
} sector_buf_block_t;

typedef struct {
    sector_buf_block_t* sector_buf;
    uint32_t max_sector_index;
    uint32_t max_page_index;
    uint32_t sector_buffered;
    uint32_t pages_buffered;
    uint32_t max_buffer_pages;
    uint32_t last_counter;
    uint32_t last_counter_check;
    int enabled;
} sd_buffer_t;

static sd_buffer_t _sd_buffer;

/* Serializes device IO and the sector cache: with multi_task IPC servers
 * (e.g. sdfsd) the read/write paths run concurrently in worker threads,
 * and neither the SD host nor _sd_buffer is reentrant. Initialized in
 * sd_init_ex while still single-threaded (lazy init on first lock would
 * race between two threads). */
static pthread_mutex_t _sd_io_lock = 0;

static inline void sd_io_lock(void) {
    pthread_mutex_lock(&_sd_io_lock);
}

static inline void sd_io_unlock(void) {
    pthread_mutex_unlock(&_sd_io_lock);
}

static sector_buf_block_t* sector_buf_new(uint32_t page_num) {
    if(page_num == 0)
        return NULL;
    uint32_t block_num = page_num / BUF_BLOCK_SIZE;
    if((page_num % BUF_BLOCK_SIZE) != 0)
        block_num++;
    sector_buf_block_t* ret = (sector_buf_block_t*)malloc(sizeof(sector_buf_block_t)*block_num);
    if(ret == NULL)
        return NULL;
    memset(ret, 0, sizeof(sector_buf_block_t)*block_num);
    return ret;
}

static void sector_buf_block_free(sector_buf_block_t* buf_block) {
    if(buf_block->pages == NULL)
        return;
    for(uint32_t i = 0; i < BUF_BLOCK_SIZE; i++) {
        if(buf_block->pages[i].data != NULL) {
            free(buf_block->pages[i].data);
            if(_sd_buffer.sector_buffered >= SD_BUF_PAGE_SECTORS)
                _sd_buffer.sector_buffered -= SD_BUF_PAGE_SECTORS;
            else
                _sd_buffer.sector_buffered = 0;
            if(_sd_buffer.pages_buffered > 0)
                _sd_buffer.pages_buffered--;
        }
    }
    free(buf_block->pages);
    buf_block->pages = NULL;
}

static void sector_buf_free(sector_buf_block_t* buffer) {
    if(buffer == NULL)
        return;
    uint32_t block_num = _sd_buffer.max_page_index / BUF_BLOCK_SIZE;
    if((_sd_buffer.max_page_index % BUF_BLOCK_SIZE) != 0)
        block_num++;
    while(block_num > 0) {
        sector_buf_block_free(&buffer[block_num-1]);
        block_num--;
    }
    free(buffer);
}

/* Per-page aging eviction: free pages whose last touch falls in the
 * older half of the access history, stopping once occupancy drops to
 * half the budget so one overflow cannot wipe the whole cache. Hot
 * metadata pages are touched on every fs operation and survive; cold
 * streaming leftovers go first. */
static inline void free_buffer_block_by_priority() {
    if((_sd_buffer.last_counter_check + 2) > _sd_buffer.last_counter)
        return;
    uint32_t counter_check = (_sd_buffer.last_counter - _sd_buffer.last_counter_check) / 2;
    uint32_t target = _sd_buffer.max_buffer_pages / 2;

    uint32_t block_num = _sd_buffer.max_page_index / BUF_BLOCK_SIZE;
    if((_sd_buffer.max_page_index % BUF_BLOCK_SIZE) != 0)
        block_num++;
    while(block_num > 0 && _sd_buffer.pages_buffered > target) {
        sector_buf_block_t* buf_block = &_sd_buffer.sector_buf[block_num-1];
        if(buf_block->pages != NULL) {
            for(uint32_t i = 0; i < BUF_BLOCK_SIZE; i++) {
                sector_buf_page_t* page = &buf_block->pages[i];
                if(page->data != NULL && page->counter < counter_check) {
                    free(page->data);
                    page->data = NULL;
                    page->valid = 0;
                    if(_sd_buffer.sector_buffered >= SD_BUF_PAGE_SECTORS)
                        _sd_buffer.sector_buffered -= SD_BUF_PAGE_SECTORS;
                    else
                        _sd_buffer.sector_buffered = 0;
                    if(_sd_buffer.pages_buffered > 0)
                        _sd_buffer.pages_buffered--;
                    if(_sd_buffer.pages_buffered <= target)
                        break;
                }
            }
        }
        block_num--;
    }
    _sd_buffer.last_counter_check = counter_check;
}

static inline sector_buf_page_t* sector_buf_page(uint32_t index, int create) {
    index -= _partition.start_sector;
    if(_sd_buffer.sector_buf == NULL || _sd_buffer.max_page_index == 0)
        return NULL;
    uint32_t page_index = index / SD_BUF_PAGE_SECTORS;
    if(page_index >= _sd_buffer.max_page_index)
        return NULL;

    uint32_t block_index = page_index / BUF_BLOCK_SIZE;
    uint32_t slot = page_index % BUF_BLOCK_SIZE;
    sector_buf_block_t* buf_block = &_sd_buffer.sector_buf[block_index];
    if(buf_block->pages == NULL) {
        if(!create)
            return NULL;
        buf_block->pages = (sector_buf_page_t*)malloc(sizeof(sector_buf_page_t)*BUF_BLOCK_SIZE);
        if(buf_block->pages == NULL)
            return NULL;
        memset(buf_block->pages, 0, sizeof(sector_buf_page_t)*BUF_BLOCK_SIZE);
    }
    return &buf_block->pages[slot];
}

static inline void sector_buf_set(uint32_t index, const void* data) {
    if(_sd_buffer.max_buffer_pages == 0)
        return;
    if(_sd_buffer.pages_buffered >= _sd_buffer.max_buffer_pages) { //overflowed, evict cold pages
        free_buffer_block_by_priority();
    }

    sector_buf_page_t* page = sector_buf_page(index, 1);
    if(page == NULL)
        return;
    if(page->data == NULL) {
        page->data = (uint8_t*)malloc(SD_BUF_PAGE_SIZE);
        if(page->data == NULL)
            return; //OOM: skip caching instead of memcpy into a NULL slot
        page->valid = 0;
        _sd_buffer.pages_buffered++;
    }

    uint32_t off = (index - _partition.start_sector) % SD_BUF_PAGE_SECTORS;
    memcpy(page->data + off * SECTOR_SIZE, data, SECTOR_SIZE);
    if(!(page->valid & (1U << off))) {
        page->valid |= (uint8_t)(1U << off);
        _sd_buffer.sector_buffered++; //count populated sectors, not set calls
    }
    _sd_buffer.last_counter++;
    page->counter = _sd_buffer.last_counter;
}

static inline void* sector_buf_get(uint32_t index) {
    if(_sd_buffer.sector_buffered == 0)
        return NULL;
    sector_buf_page_t* page = sector_buf_page(index, 0);
    if(page == NULL || page->data == NULL)
        return NULL;
    uint32_t off = (index - _partition.start_sector) % SD_BUF_PAGE_SECTORS;
    if(!(page->valid & (1U << off)))
        return NULL;
    _sd_buffer.last_counter++;
    page->counter = _sd_buffer.last_counter;
    return page->data + off * SECTOR_SIZE;
}

/* Drop any cached sectors covering [sector, sector+count). A failed card
 * write may have programmed a prefix of the range while the cache still
 * holds the pre-write bytes, so those sectors must be re-fetched from the
 * device on the next read instead of serving stale data (same discipline
 * as the bsp-level write cache's invalidate-on-failure). */
static inline void sector_buf_invalidate(uint32_t sector, uint32_t count) {
    if(_sd_buffer.sector_buf == NULL || _sd_buffer.max_page_index == 0)
        return;
    for(uint32_t i = 0; i < count; i++) {
        uint32_t index = (sector + i) - _partition.start_sector;
        if(index >= _sd_buffer.max_sector_index)
            continue;
        sector_buf_page_t* page = sector_buf_page(sector + i, 0);
        if(page == NULL || page->data == NULL)
            continue;
        uint32_t off = index % SD_BUF_PAGE_SECTORS;
        if(page->valid & (1U << off)) {
            page->valid &= (uint8_t)~(1U << off);
            if(_sd_buffer.sector_buffered > 0)
                _sd_buffer.sector_buffered--;
        }
    }
}

//sd arch functions 
static int32_t (*sd_init_arch)(void);
static int32_t (*sd_flush_arch)(void);
static int32_t (*sd_read_sector_arch)(int32_t sector, void* buf);
static int32_t (*sd_read_sectors_arch)(int32_t sector, void* buf, uint32_t count);
static int32_t (*sd_write_sector_arch)(int32_t sector, const void* buf);
static int32_t (*sd_write_sectors_arch)(int32_t sector, const void* buf, uint32_t count);

int32_t sd_read_sector(int32_t sector, void* buf) {
    int32_t ret = 0;

    sd_io_lock();
    if(_sd_buffer.enabled) {
        void* b = sector_buf_get(sector);
        if(b != NULL) {
            memcpy(buf, b, SECTOR_SIZE);
            ret = SECTOR_SIZE;
        }
    }
    if(ret == 0 && sd_read_sector_arch(sector, buf) == 0) {
        if(_sd_buffer.enabled)
            sector_buf_set(sector, buf);
        ret = SECTOR_SIZE;
    }
    sd_io_unlock();
    return ret;
}

static int32_t sd_read_sectors_arch_fallback(int32_t sector, void* buf, uint32_t count) {
    char* p = (char*)buf;

    for(uint32_t i = 0; i < count; i++) {
        if(sd_read_sector_arch(sector + (int32_t)i, p + (i * SECTOR_SIZE)) != 0)
            return -1;
    }
    return 0;
}

int32_t sd_read_sectors(int32_t sector, void* buf, uint32_t count) {
    char* p = (char*)buf;
    uint32_t remaining = count;
    int32_t ret = 0;

    if(count == 0)
        return 0;

    sd_io_lock();
    while(remaining > 0) {
        uint32_t cached = 0;

        if(_sd_buffer.enabled) {
            while(cached < remaining) {
                void* b = sector_buf_get(sector + (int32_t)cached);
                if(b == NULL)
                    break;
                memcpy(p + (cached * SECTOR_SIZE), b, SECTOR_SIZE);
                cached++;
            }
        }

        if(cached == remaining) {
            ret = (int32_t)(count * SECTOR_SIZE);
            goto out;
        }

        sector += (int32_t)cached;
        p += cached * SECTOR_SIZE;
        remaining -= cached;

        uint32_t uncached = 1;
        if(_sd_buffer.enabled) {
            while(uncached < remaining && sector_buf_get(sector + (int32_t)uncached) == NULL)
                uncached++;
        }
        else {
            uncached = remaining;
        }

        if(sd_read_sectors_arch != NULL) {
            if(sd_read_sectors_arch(sector, p, uncached) != 0)
                goto out;
        }
        else if(sd_read_sectors_arch_fallback(sector, p, uncached) != 0) {
            goto out;
        }

        /* Streaming bypass: bulk runs land in the caller buffer only,
         * keeping hot metadata pages resident (bsp-cache discipline). */
        if(_sd_buffer.enabled && uncached < SD_BUF_STREAM_SECTORS) {
            for(uint32_t i = 0; i < uncached; i++)
                sector_buf_set(sector + (int32_t)i, p + (i * SECTOR_SIZE));
        }

        sector += (int32_t)uncached;
        p += uncached * SECTOR_SIZE;
        remaining -= uncached;
    }

    ret = (int32_t)(count * SECTOR_SIZE);
out:
    sd_io_unlock();
    return ret;
}

int32_t sd_write_sector(int32_t sector, const void* buf) {
    int32_t ret = 0;

    sd_io_lock();
    if(sd_write_sector_arch(sector, buf) == 0)  {
        if(_sd_buffer.enabled)
            sector_buf_set(sector, buf);
        ret = SECTOR_SIZE;
    }
    else if(_sd_buffer.enabled) {
        /* the write may have left the sector partly programmed: drop any
         * cached copy so a later read re-fetches the device truth */
        sector_buf_invalidate((uint32_t)sector, 1);
    }
    sd_io_unlock();
    return ret;
}

int32_t sd_write_sectors(int32_t sector, const void* buf, uint32_t count) {
    const char* p = (const char*)buf;
    int32_t ret = 0;
    uint32_t total = count;

    if(count == 0)
        return 0;

    sd_io_lock();
    if(sd_write_sectors_arch != NULL) {
        if(sd_write_sectors_arch(sector, buf, count) == 0) {
            if(_sd_buffer.enabled) {
                if(count < SD_BUF_STREAM_SECTORS) {
                    for(uint32_t i = 0; i < count; i++)
                        sector_buf_set(sector + (int32_t)i, p + (i * SECTOR_SIZE));
                }
                else {
                    /* streaming bypass: do not populate, but the device
                     * now holds new truth, so any resident cached sectors
                     * in the range must be dropped, never served stale */
                    sector_buf_invalidate((uint32_t)sector, count);
                }
            }
            ret = (int32_t)(count * SECTOR_SIZE);
        }
        else if(_sd_buffer.enabled) {
            /* the card may have programmed a prefix before failing:
             * invalidate the whole range so no stale sector is served */
            sector_buf_invalidate((uint32_t)sector, count);
        }
        sd_io_unlock();
        return ret;
    }

    while(count > 0) {
        if(sd_write_sector_arch(sector, p) != 0) {
            if(_sd_buffer.enabled)
                sector_buf_invalidate((uint32_t)sector, 1);
            sd_io_unlock();
            return 0;
        }
        if(_sd_buffer.enabled && total < SD_BUF_STREAM_SECTORS)
            sector_buf_set(sector, p);
        sector++;
        count--;
        p += SECTOR_SIZE;
    }
    /* bypassed bulk write: drop any resident cached sectors in the range */
    if(_sd_buffer.enabled && total >= SD_BUF_STREAM_SECTORS)
        sector_buf_invalidate((uint32_t)(sector - (int32_t)total), total);
    ret = (int32_t)(p - (const char*)buf);
    sd_io_unlock();
    return ret;
}

int32_t sd_read(int32_t block, void* buf) {
    int32_t n = (int32_t)(_ext2_block_size / SECTOR_SIZE);
    int32_t sector = block * n + _partition.start_sector;
    if(sd_read_sectors(sector, buf, (uint32_t)n) != (n * SECTOR_SIZE))
        return -1;
    return 0;
}

int32_t sd_read_blocks(int32_t block, void* buf, uint32_t count) {
    int32_t n = (int32_t)(_ext2_block_size / SECTOR_SIZE);
    int32_t sector = block * n + _partition.start_sector;
    uint32_t sectors = count * (uint32_t)n;
    if(count == 0)
        return 0;
    if(sd_read_sectors(sector, buf, sectors) != (int32_t)(count * _ext2_block_size))
        return -1;
    return 0;
}

int32_t sd_write(int32_t block, const void* buf) {
    int32_t n = (int32_t)(_ext2_block_size / SECTOR_SIZE);
    int32_t sector = block * n + _partition.start_sector;

    if(sd_write_sectors(sector, buf, (uint32_t)n) != (n * SECTOR_SIZE))
        return -1;
    return 0;
}

int32_t sd_write_blocks(int32_t block, const void* buf, uint32_t count) {
    int32_t n = (int32_t)(_ext2_block_size / SECTOR_SIZE);
    int32_t sector = block * n + _partition.start_sector;
    uint32_t sectors = count * (uint32_t)n;

    if(count == 0)
        return 0;
    if(sd_write_sectors(sector, buf, sectors) != (int32_t)(count * _ext2_block_size))
        return -1;
    return 0;
}

int32_t sd_set_block_size(uint32_t block_size) {
    if(block_size != 1024 && block_size != 2048 && block_size != 4096)
        return -1;
    _ext2_block_size = block_size;
    return 0;
}

uint32_t sd_get_block_size(void) {
    return _ext2_block_size;
}

#define PARTITION_MAX 4
static partition_t _partitions[PARTITION_MAX];

int32_t read_partition(void) {
    uint8_t sector[512];
    if(sd_read_sector(0, sector) != SECTOR_SIZE)
        return -1;
    //check magic 
    if(sector[510] != 0x55 || sector[511] != 0xAA) 
        return -1;

    memcpy(_partitions, sector+0x1BE, sizeof(partition_t)*PARTITION_MAX);
    return 0;
}

int32_t partition_get(uint32_t id, partition_t* p) {
    if(id >= PARTITION_MAX)
        return -1;
    memcpy(p, &_partitions[id], sizeof(partition_t));
    return 0;
}

int32_t sd_set_max_sector_index(uint32_t max_index) {
    if(_sd_buffer.sector_buf != NULL) {
        sector_buf_free(_sd_buffer.sector_buf);
        _sd_buffer.sector_buf = NULL;
    }
    _sd_buffer.max_sector_index = max_index;
    _sd_buffer.max_page_index = (max_index + SD_BUF_PAGE_SECTORS - 1) / SD_BUF_PAGE_SECTORS;
    _sd_buffer.sector_buffered = 0;
    _sd_buffer.pages_buffered = 0;
    _sd_buffer.last_counter = 0;
    _sd_buffer.last_counter_check = 0;
    if(_sd_buffer.enabled)
        _sd_buffer.sector_buf = sector_buf_new(_sd_buffer.max_page_index);
    return 0;
}

void sd_set_buffer_size(uint32_t size) {
    if(!_sd_buffer.enabled || _sd_buffer.max_sector_index == 0) {
        _sd_buffer.max_buffer_pages = 0;
        return;
    }
    uint32_t max_sectors = size / SECTOR_SIZE;
    if(max_sectors > _sd_buffer.max_sector_index)
        max_sectors = _sd_buffer.max_sector_index;
    _sd_buffer.max_buffer_pages = (max_sectors + SD_BUF_PAGE_SECTORS - 1) / SD_BUF_PAGE_SECTORS;
    if(_sd_buffer.max_buffer_pages > _sd_buffer.max_page_index)
        _sd_buffer.max_buffer_pages = _sd_buffer.max_page_index;
}

void sd_enable_sector_buffer(int enabled) {
    if(_sd_buffer.sector_buf != NULL) {
        sector_buf_free(_sd_buffer.sector_buf);
        _sd_buffer.sector_buf = NULL;
    }
    _sd_buffer.max_sector_index = 0;
    _sd_buffer.max_page_index = 0;
    _sd_buffer.sector_buffered = 0;
    _sd_buffer.pages_buffered = 0;
    _sd_buffer.max_buffer_pages = 0;
    _sd_buffer.last_counter = 0;
    _sd_buffer.last_counter_check = 0;
    _sd_buffer.enabled = enabled != 0;
}

/* Platforms with a live device queue must stop it before exec or exit. */
extern void bsp_sd_quit(void) __attribute__((weak));

int32_t sd_quit(void) {
    if(bsp_sd_quit)
        bsp_sd_quit();
    sector_buf_free(_sd_buffer.sector_buf);
    _sd_buffer.sector_buf = NULL;
    _sd_buffer.max_sector_index = 0;
    _sd_buffer.max_page_index = 0;
    _sd_buffer.sector_buffered = 0;
    _sd_buffer.pages_buffered = 0;
    return 0;
}

int32_t sd_flush(void) {
    if(sd_flush_arch == NULL)
        return 0;

    sd_io_lock();
    int32_t ret = sd_flush_arch();
    sd_io_unlock();
    return ret;
}

int32_t sd_init(sd_init_func init, sd_read_sector_func rd, sd_write_sector_func wr) {
    return sd_init_ex(init, rd, NULL, wr, NULL, NULL);
}

int32_t sd_init_ex(sd_init_func init, sd_read_sector_func rd, sd_read_sectors_func rds,
        sd_write_sector_func wr, sd_write_sectors_func wrs, sd_flush_func flsh) {
    /* init the IO lock while still single-threaded; every later user of
     * this library reaches the lock through the public IO entry points */
    pthread_mutex_init(&_sd_io_lock, NULL);

    memset(&_sd_buffer, 0, sizeof(sd_buffer_t));
    memset(&_partition, 0, sizeof(partition_t));
    _sd_buffer.enabled = 1;

    sd_init_arch = init;
    sd_read_sector_arch = rd;
    sd_read_sectors_arch = rds;
    sd_write_sector_arch = wr;
    sd_write_sectors_arch = wrs;
    sd_flush_arch = flsh;

    if(sd_init_arch() != 0)
        return -1;

    _partition.start_sector = (uint32_t)get_rootfs_entry(sd_read_sector);
    return 0;
}

#ifdef __cplusplus
}
#endif
