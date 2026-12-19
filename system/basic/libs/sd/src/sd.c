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

static partition_t _partition;
static uint32_t _ext2_block_size = EXT2_DEFAULT_BLOCK_SIZE;

typedef struct {
    ewokos_addr_t* data;
    uint32_t counter; //for mark free priority
} sector_buf_block_t;

typedef struct {
    sector_buf_block_t* sector_buf;
    uint32_t max_sector_index;
    uint32_t sector_buffered;
    uint32_t max_buffer_num;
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

static sector_buf_block_t* sector_buf_new(uint32_t num) {
    if(num == 0)
        return NULL;
    uint32_t block_num = num / BUF_BLOCK_SIZE;
    if((num % BUF_BLOCK_SIZE) != 0)
        block_num++;
    sector_buf_block_t* ret = (sector_buf_block_t*)malloc(sizeof(sector_buf_block_t)*block_num);
    if(ret == NULL)
        return NULL;
    memset(ret, 0, sizeof(sector_buf_block_t)*block_num);
    return ret;
}

static void sector_buf_free(sector_buf_block_t* buffer) {
    if(buffer == NULL)
        return;
    uint32_t block_num = _sd_buffer.max_sector_index / BUF_BLOCK_SIZE;
    if((_sd_buffer.max_sector_index % BUF_BLOCK_SIZE) != 0)
        block_num++;
    while(block_num > 0) {
        if(buffer[block_num-1].data != NULL) {
            for(uint32_t i=0; i<BUF_BLOCK_SIZE; i++) {
                if(buffer[block_num-1].data[i] != 0)
                    free((void*)buffer[block_num-1].data[i]);
            }
            free((void*)buffer[block_num-1].data);
        }
        block_num--;
    }
    free(buffer);
}

static inline void free_buffer_block_by_priority() {
    if((_sd_buffer.last_counter_check + 2) > _sd_buffer.last_counter)
        return;
    uint32_t counter_check = (_sd_buffer.last_counter - _sd_buffer.last_counter_check) / 2; //free half of buffer	

    uint32_t block_num = _sd_buffer.max_sector_index / BUF_BLOCK_SIZE;
    while(block_num > 0) {
        sector_buf_block_t* buf_block = &_sd_buffer.sector_buf[block_num-1];
        if(buf_block->data != NULL && 
                buf_block->counter < counter_check) {
            for(uint32_t i=0; i<BUF_BLOCK_SIZE; i++) {
                if(buf_block->data[i] != 0) {
                    free((void*)buf_block->data[i]);
                    buf_block->data[i] = 0;
                    if(_sd_buffer.sector_buffered > 0)
                        _sd_buffer.sector_buffered--;
                }
            }
            free((void*)buf_block->data);
            buf_block->data = 0;
        }
        block_num--;
    }
    _sd_buffer.last_counter_check = counter_check;
}

static inline void sector_buf_set(uint32_t index, const void* data) {
    index -= _partition.start_sector;
    if(_sd_buffer.sector_buf == NULL || _sd_buffer.max_sector_index == 0 || index >= _sd_buffer.max_sector_index)
        return;

    if(_sd_buffer.sector_buffered >= _sd_buffer.max_buffer_num) { //overflowed, clear all buffer 
        free_buffer_block_by_priority();
        if(_sd_buffer.sector_buf == NULL)
            return;
    }

    uint32_t block_index = index / BUF_BLOCK_SIZE;
    index = index % BUF_BLOCK_SIZE;
    if(_sd_buffer.sector_buf[block_index].data == NULL) {
        uint32_t sz = sizeof(ewokos_addr_t) * BUF_BLOCK_SIZE;
        _sd_buffer.sector_buf[block_index].data = (ewokos_addr_t*)malloc(sz);
        if(_sd_buffer.sector_buf[block_index].data == NULL)
            return;
        memset(_sd_buffer.sector_buf[block_index].data, 0, sz);
    }

    if(_sd_buffer.sector_buf[block_index].data[index] == 0) {
        _sd_buffer.sector_buf[block_index].data[index] = (ewokos_addr_t)malloc(SECTOR_SIZE);
        if(_sd_buffer.sector_buf[block_index].data[index] == 0)
            return; //OOM: skip caching instead of memcpy into a NULL slot
        _sd_buffer.sector_buffered++; //count populated slots, not set calls
    }

    memcpy((void*)_sd_buffer.sector_buf[block_index].data[index], data, SECTOR_SIZE);
    _sd_buffer.last_counter++;
    _sd_buffer.sector_buf[block_index].counter = _sd_buffer.last_counter;
}

static inline void* sector_buf_get(uint32_t index) {
    index -= _partition.start_sector;
    if(_sd_buffer.sector_buf == NULL || _sd_buffer.sector_buffered == 0 || index >= _sd_buffer.max_sector_index) {
        return NULL;
    }

    uint32_t block_index = index / BUF_BLOCK_SIZE;
    index = index % BUF_BLOCK_SIZE;
    if(_sd_buffer.sector_buf[block_index].data == NULL)
        return NULL;
    _sd_buffer.last_counter++;
    _sd_buffer.sector_buf[block_index].counter = _sd_buffer.last_counter;
    return (void*)_sd_buffer.sector_buf[block_index].data[index];
}

/* Drop any cached sectors covering [sector, sector+count). A failed card
 * write may have programmed a prefix of the range while the cache still
 * holds the pre-write bytes, so those sectors must be re-fetched from the
 * device on the next read instead of serving stale data (same discipline
 * as the bsp-level write cache's invalidate-on-failure). */
static inline void sector_buf_invalidate(uint32_t sector, uint32_t count) {
    if(_sd_buffer.sector_buf == NULL || _sd_buffer.max_sector_index == 0)
        return;
    for(uint32_t i = 0; i < count; i++) {
        uint32_t index = (sector + i) - _partition.start_sector;
        if(index >= _sd_buffer.max_sector_index)
            continue;
        uint32_t block_index = index / BUF_BLOCK_SIZE;
        uint32_t slot = index % BUF_BLOCK_SIZE;
        if(_sd_buffer.sector_buf[block_index].data == NULL)
            continue;
        if(_sd_buffer.sector_buf[block_index].data[slot] != 0) {
            free((void*)_sd_buffer.sector_buf[block_index].data[slot]);
            _sd_buffer.sector_buf[block_index].data[slot] = 0;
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

        if(_sd_buffer.enabled) {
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

    if(count == 0)
        return 0;

    sd_io_lock();
    if(sd_write_sectors_arch != NULL) {
        if(sd_write_sectors_arch(sector, buf, count) == 0) {
            if(_sd_buffer.enabled) {
                for(uint32_t i = 0; i < count; i++)
                    sector_buf_set(sector + (int32_t)i, p + (i * SECTOR_SIZE));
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
        if(_sd_buffer.enabled)
            sector_buf_set(sector, p);
        sector++;
        count--;
        p += SECTOR_SIZE;
    }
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
    _sd_buffer.sector_buffered = 0;
    _sd_buffer.last_counter = 0;
    _sd_buffer.last_counter_check = 0;
    if(_sd_buffer.enabled)
        _sd_buffer.sector_buf = sector_buf_new(max_index);
    return 0;
}

void sd_set_buffer_size(uint32_t size) {
    if(!_sd_buffer.enabled || _sd_buffer.max_sector_index == 0) {
        _sd_buffer.max_buffer_num = 0;
        return;
    }
    _sd_buffer.max_buffer_num = size / SECTOR_SIZE;
    if(_sd_buffer.max_buffer_num > _sd_buffer.max_sector_index)
        _sd_buffer.max_buffer_num = _sd_buffer.max_sector_index;
}

void sd_enable_sector_buffer(int enabled) {
    if(_sd_buffer.sector_buf != NULL) {
        sector_buf_free(_sd_buffer.sector_buf);
        _sd_buffer.sector_buf = NULL;
    }
    _sd_buffer.max_sector_index = 0;
    _sd_buffer.sector_buffered = 0;
    _sd_buffer.max_buffer_num = 0;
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
