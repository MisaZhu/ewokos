#include <stdlib.h>
#include <unistd.h>
#include <pthread.h>
#include <ewoksys/wait.h>
#include <string.h>
#include <ewoksys/ipc.h>
#include <ewoksys/vfs.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/syscall.h>
#include <ewoksys/sys.h>
#include <ewoksys/proc.h>
#include <ewoksys/klog.h>
#include <ewoksys/kernel_tic.h>
#include <fcntl.h>
#include <sys/errno.h>
#include <sd/sd.h>
#include <sd/partition.h>
#include <ext3/ext3fs.h>
#include <stdio.h>
#include <bsp/bsp_sd.h>
#include <bsp/bsp_bootfs.h>
#include <bsp/bsp_nvme.h>
#include <ewoksys/usbmsc.h>
#include <ewoksys/dma.h>

/* The NVMe backend rides the shared <bsp/bsp_nvme.h> block API: the
 * machine-specific bsp_nvme_init() owns controller bring-up (and fails
 * on machines without an NVMe controller); this file only adds the
 * partition-table offset and the ext3 block translation. */

#define SD_BUFFER_SIZE (1024*1024*64) //64M buffer size

/*
 * Locking model (multi_task IPC: every FS request runs in its own
 * kernel-spawned worker thread):
 *
 *   _fs_lock (rwlock) guards all shared fs state: the ext3 handle
 *   (dirty-block cache, journal, bitmaps), the inode cache list and
 *   the sd sector cache reached through it.
 *     - read-only requests (read/get/kids/mount) take it SHARED so
 *       concurrent readers run in parallel;
 *     - every mutating request (write/create/open/set/flush/close/
 *       dup/unlink) takes it EXCLUSIVE, so no two writes can ever
 *       interleave.
 *   The sd layer serializes its own device IO on top of this.
 *
 *   Synchronous IPC back into vfsd (vfs_new_nodes/vfs_del_node) must
 *   happen OUTSIDE the lock: vfsd's async driver worker may at that
 *   moment be parked on this server (FS_CMD_KIDS) behind a locked-out
 *   worker, so holding _fs_lock across a vfsd round trip can close a
 *   wait cycle between the two daemons.
 */
static pthread_rwlock_t _fs_lock = {0};
static void ra_invalidate(void);
static usbfs_stats_t _io_stats;
/* VFS mount point of this daemon; path-based ops (unlink/rmdir) receive
 * absolute VFS paths and must strip this prefix before resolving inside
 * the ext3 namespace, whose root IS the mount point. */
static const char* _sdfsd_mnt = "/";

static uint32_t profile_us(void) {
    uint64_t ns = 0;
    kernel_tic_nsec(&ns);
    return (uint32_t)(ns / 1000);
}

static void profile_lock(uint32_t start, int write) {
    uint32_t elapsed = profile_us() - start;
    uint32_t* total = write ? &_io_stats.write_wait_us : &_io_stats.read_wait_us;
    uint32_t* maximum = write ? &_io_stats.write_wait_max_us : &_io_stats.read_wait_max_us;
    __atomic_fetch_add(write ? &_io_stats.writers : &_io_stats.readers, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(total, elapsed, __ATOMIC_RELAXED);
    uint32_t old = __atomic_load_n(maximum, __ATOMIC_RELAXED);
    while (elapsed > old && !__atomic_compare_exchange_n(maximum, &old, elapsed,
                0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}

static inline void fs_rdlock(void) {
    uint32_t start = profile_us();
    pthread_rwlock_rdlock(&_fs_lock);
    profile_lock(start, 0);
}

static inline void fs_wrlock(void) {
    uint32_t start = profile_us();
    pthread_rwlock_wrlock(&_fs_lock);
    profile_lock(start, 1);
}

static inline void fs_unlock(void) {
    pthread_rwlock_unlock(&_fs_lock);
}


/*
 * Root filesystem driver for the sd card, serving both ext2 and ext3.
 *
 * At startup ext3_probe() classifies the filesystem: ext3 (a usable
 * internal journal) is checked FIRST and preferred; a filesystem
 * without a journal is mounted as plain ext2.  Both cases run through
 * the ext3 library: on ext3 every metadata update is journaled and
 * made crash-safe by ext3_commit(); on ext2 the same code paths fall
 * back to direct synchronous writes (ext2 compatible mode), giving
 * exactly the old ext2 driver's behaviour.
 *
 * ext3_commit() is issued after every metadata-modifying operation
 * (create, unlink, set, open(O_TRUNC), flush, close) so a crash at
 * any point is repaired by replaying the journal at the next mount.
 * File DATA is written directly (ordered data mode): it is always on
 * the card before the metadata referencing it is committed.
 */

/*
 * Inode cache keyed by vfs node, shared by all fds of the same file.
 * The old per-(fd,pid,node) entries each held a private copy of the
 * inode: two fds writing the same file diverged (stale i_size/i_block),
 * and the later flush overwrote the earlier one on disk, losing data.
 * refs tracks driver-side fd references: +1 per open (FS_CMD_OPEN) and
 * per fork-inherited fd (FS_CMD_DUP), -1 per close (FS_CMD_CLOSE).
 */
typedef struct inode_cache {
    int refs;
    ewokos_addr_t node;
    uint32_t ino;
    uint8_t dirty;
    EXT3_INODE inode;
    struct inode_cache* next;
} inode_cache_t;

static inode_cache_t* _inode_cache = NULL;

static void set_fsinfo_stat(node_stat_t* stat, EXT3_INODE* inode);
static void set_inode_stat(node_stat_t* stat, EXT3_INODE* inode);

/* The same ext3 server is used for the on-board SD card and for a USB MSC
 * disk selected by init.  USB MSC transports 512-byte sectors; the ext3
 * library's block size is changed through sd_set_block_size() while it
 * probes the superblock, so the callbacks below derive their sector count
 * from sd_get_block_size() on every request. */
static int _usb_mode = 0;
static int _usb_dev_pid = -1;
static uint32_t _usb_partition_start = 0;
/* Per-request sector cap advertised by usbhostd USBMSC_CMD_INFO; defaults to
 * the legacy 8-sector contract for backends that do not report one. */
static uint32_t _usb_max_sectors = USBMSC_MAX_SECTORS;
static uint32_t _usb_write_max = USBMSC_MAX_SECTORS;
/* "-b" serves a firmware boot initramfs through the bsp_bootfs backend
 * implemented by this machine's libbsp (see <bsp/bsp_bootfs.h>). */
static int _boot_mode = 0;
/* "-n" serves the first ext3 partition of the NVMe disk through the
 * machine's bsp_nvme block backend.  _nvme_partition_start is the
 * partition's first LBA; all block callbacks add it on every transfer. */
static int _nvme_mode = 0;
static uint64_t _nvme_partition_start = 0;
/* Last LBA (inclusive) of the mounted partition; the raw block interface
 * below refuses writes inside [_nvme_partition_start, _nvme_partition_end]. */
static uint64_t _nvme_partition_end = 0;

static int usb_msc_io(int write, int32_t sector, void* buf, uint32_t count) {
    proto_t in, out;
    int ret = -1;

    if (count == 0 || sector < 0 ||
            count > (write ? _usb_write_max : _usb_max_sectors) ||
            (uint64_t)(uint32_t)sector + _usb_partition_start + count >
                    0x100000000ULL)
        return -1;
    PF->init(&in)->addi(&in,
            (ewokos_addr_t)((uint32_t)sector + _usb_partition_start))->addi(&in, count);
    if (write)
        PF->add(&in, buf, count * SECTOR_SIZE);
    PF->init(&out);
    uint32_t start = profile_us();
    if (dev_cntl_by_pid(_usb_dev_pid, write ? USBMSC_CMD_WRITE : USBMSC_CMD_READ,
            &in, &out) == 0) {
        if (write) {
            ret = 0;
        } else {
            int32_t size = 0;
            void* data = proto_read(&out, &size);
            if (data != NULL && size == (int32_t)(count * SECTOR_SIZE)) {
                memcpy(buf, data, (size_t)size);
                ret = 0;
            }
        }
    }
    __atomic_fetch_add(&_io_stats.io_calls, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&_io_stats.io_bytes, count * SECTOR_SIZE, __ATOMIC_RELAXED);
    __atomic_fetch_add(&_io_stats.io_us, profile_us() - start, __ATOMIC_RELAXED);
    PF->clear(&in);
    PF->clear(&out);
    return ret;
}

#include "usb_ext_read.h"

static int32_t usb_ext_write_blocks(int32_t block, const void* buf, uint32_t count) {
    uint32_t block_size = sd_get_block_size();
    uint32_t sectors = block_size / SECTOR_SIZE;
    const uint8_t* p = (const uint8_t*)buf;
    if (block < 0 || sectors == 0 || block_size % SECTOR_SIZE != 0)
        return -1;
    if (count == 0)
        return 0;
    uint64_t first = (uint64_t)(uint32_t)block * sectors;
    uint64_t left = (uint64_t)count * sectors;
    if (first + left > 0x80000000ULL)
        return -1;
    while (left != 0) {
        uint32_t max = __atomic_load_n(&_usb_write_max, __ATOMIC_RELAXED);
        uint32_t n = left > max ? max : (uint32_t)left;
        if (usb_msc_io(1, (int32_t)first, (void*)p, n) != 0) {
            if (n == 1)
                return -1;
            /* Same compatibility fallback as reads: step the write chunk
             * down for bridges that cannot complete large WRITE10 phases. */
            uint32_t next = n > 1 ? n / 2 : 1;
            if (next < 1)
                next = 1;
            __atomic_store_n(&_usb_write_max, next, __ATOMIC_RELAXED);
            klog("sdfsd: USB bulk write failed, chunk sectors=%u\n", next);
            continue;
        }
        first += n;
        left -= n;
        p += n * SECTOR_SIZE;
    }
    return 0;
}

static int32_t usb_ext_write_block(int32_t block, const void* buf) {
    return usb_ext_write_blocks(block, buf, 1);
}

static int32_t usb_read_sector(int32_t sector, void* buf) {
    return usb_msc_io(0, sector, buf, 1) == 0 ? SECTOR_SIZE : -1;
}

/* The ext3 library selects the device block size through
 * sd_set_block_size() (1024/2048/4096); every fs-block request below is
 * translated into that many NVMe LBAs at the partition offset. */
static uint32_t nvme_lba_size(void) {
    uint32_t bs = bsp_nvme_get_block_size();
    return bs != 0 ? bs : SECTOR_SIZE;
}

/* Byte-addressed NVMe I/O so partition scanning and ext3 probe work for
 * both 512-byte and 4K logical-block namespaces (Apple M4 is 4Kn). */
static int nvme_read_range(uint64_t byte_off, void* buf, uint64_t len) {
    uint32_t lba_size = nvme_lba_size();
    uint8_t* out = (uint8_t*)buf;
    uint8_t bounce[4096];

    if (lba_size < SECTOR_SIZE || lba_size > sizeof(bounce) ||
            (lba_size & (lba_size - 1)) != 0)
        return -1;
    while (len > 0) {
        uint64_t lba = byte_off / lba_size;
        uint32_t off = (uint32_t)(byte_off % lba_size);
        if (off == 0 && len >= lba_size) {
            uint64_t nlb = len / lba_size;
            if (nlb > 0x7fffffffu)
                nlb = 0x7fffffffu;
            if (bsp_nvme_read(lba, out, (uint32_t)nlb) != (int32_t)nlb)
                return -1;
            uint64_t bytes = nlb * lba_size;
            out += bytes;
            byte_off += bytes;
            len -= bytes;
        } else {
            uint32_t n = lba_size - off;
            if (bsp_nvme_read(lba, bounce, 1) != 1)
                return -1;
            if (n > len)
                n = (uint32_t)len;
            memcpy(out, bounce + off, n);
            out += n;
            byte_off += n;
            len -= n;
        }
    }
    return 0;
}

static int nvme_write_range(uint64_t byte_off, const void* buf, uint64_t len) {
    uint32_t lba_size = nvme_lba_size();
    const uint8_t* in = (const uint8_t*)buf;
    uint8_t bounce[4096];

    if (lba_size < SECTOR_SIZE || lba_size > sizeof(bounce) ||
            (lba_size & (lba_size - 1)) != 0)
        return -1;
    while (len > 0) {
        uint64_t lba = byte_off / lba_size;
        uint32_t off = (uint32_t)(byte_off % lba_size);
        if (off == 0 && len >= lba_size) {
            uint64_t nlb = len / lba_size;
            if (nlb > 0x7fffffffu)
                nlb = 0x7fffffffu;
            if (bsp_nvme_write(lba, in, (uint32_t)nlb) != (int32_t)nlb)
                return -1;
            uint64_t bytes = nlb * lba_size;
            in += bytes;
            byte_off += bytes;
            len -= bytes;
        } else {
            uint32_t n = lba_size - off;
            if (bsp_nvme_read(lba, bounce, 1) != 1)
                return -1;
            if (n > len)
                n = (uint32_t)len;
            memcpy(bounce + off, in, n);
            if (bsp_nvme_write(lba, bounce, 1) != 1)
                return -1;
            in += n;
            byte_off += n;
            len -= n;
        }
    }
    return 0;
}

static int32_t nvme_ext_read_blocks(int32_t block, void* buf, uint32_t count) {
    uint32_t lba_size = nvme_lba_size();
    uint32_t fs_block = sd_get_block_size();
    uint64_t byte_off;

    if (block < 0 || lba_size == 0 || fs_block == 0)
        return -1;
    if (count == 0)
        return 0;
    byte_off = (uint64_t)_nvme_partition_start * lba_size +
            (uint64_t)(uint32_t)block * fs_block;
    return nvme_read_range(byte_off, buf, (uint64_t)count * fs_block) == 0 ? 0 : -1;
}

static int32_t nvme_ext_read_blocks_phys(int32_t block, void* buf, uint32_t count,
        uint64_t buf_phys) {
    uint32_t lba_size = nvme_lba_size();
    uint32_t fs_block = sd_get_block_size();
    if (block < 0 || lba_size == 0 || fs_block == 0 ||
            fs_block % lba_size != 0 || count == 0)
        return -1;
    uint64_t sectors = (uint64_t)count * (fs_block / lba_size);
    uint64_t first = _nvme_partition_start + (uint64_t)(uint32_t)block *
            (fs_block / lba_size);
    if (sectors > 0xffffffffULL)
        return -1;
    return bsp_nvme_read_phys(first, buf, buf_phys, (uint32_t)sectors) ==
            (int32_t)sectors ? 0 : -1;
}

/* Leaf indirect blocks are scattered, so batching them needs a scatter read.
 * The device fills this DMA bounce buffer and we copy into the caller's
 * (non-DMA) stack buffer. */
#define META_BOUNCE_BLOCKS 8
static char* _meta_bounce;
static uint64_t _meta_bounce_phys;
static pthread_mutex_t _meta_lock = PTHREAD_MUTEX_INITIALIZER;

static int32_t nvme_ext_read_scatter(const uint32_t* blocks, uint32_t n, void* buf) {
    bsp_nvme_sg_t segs[META_BOUNCE_BLOCKS];
    uint32_t lba_size = nvme_lba_size();
    uint32_t fs_block = sd_get_block_size();
    if (n == 0 || n > META_BOUNCE_BLOCKS || lba_size == 0 || fs_block == 0 ||
            fs_block % lba_size != 0 || _meta_bounce == NULL)
        return -1;
    uint32_t ratio = fs_block / lba_size;
    uint64_t total = (uint64_t)n * fs_block;
    pthread_mutex_lock(&_meta_lock);
    for (uint32_t i = 0; i < n; i++) {
        segs[i].start_lba = _nvme_partition_start + (uint64_t)blocks[i] * ratio;
        segs[i].buf_phys = _meta_bounce_phys + (uint64_t)i * fs_block;
        segs[i].bytes = fs_block;
    }
    sys_cache_op(_meta_bounce, (unsigned)total, SYS_CACHE_OP_CLEAN_INVAL);
    int32_t rc = bsp_nvme_read_sg(segs, n);
    if (rc == (int32_t)total) {
        sys_cache_op(_meta_bounce, (unsigned)total, SYS_CACHE_OP_INVAL);
        memcpy(buf, _meta_bounce, (size_t)total);
    }
    pthread_mutex_unlock(&_meta_lock);
    return rc == (int32_t)total ? 0 : -1;
}

static int32_t nvme_ext_read_runs_phys(const ext3_sg_run_t* runs, uint32_t n) {
    bsp_nvme_sg_t segs[64];
    uint32_t lba_size = nvme_lba_size();
    uint32_t fs_block = sd_get_block_size();
    uint64_t total = 0;
    if (n == 0 || n > 64 || lba_size == 0 || fs_block == 0 ||
            fs_block % lba_size != 0)
        return -1;
    uint32_t ratio = fs_block / lba_size;
    for (uint32_t i = 0; i < n; i++) {
        if (runs[i].blocks == 0)
            return -1;
        segs[i].start_lba = _nvme_partition_start +
                (uint64_t)runs[i].block * ratio;
        segs[i].buf_phys = runs[i].buf_phys;
        segs[i].bytes = (uint64_t)runs[i].blocks * fs_block;
        total += segs[i].bytes;
    }
    if (total > 0x7fffffffULL)
        return -1;
    return bsp_nvme_read_sg(segs, n) == (int32_t)total ? 0 : -1;
}

static int32_t nvme_ext_read_block(int32_t block, void* buf) {
    return nvme_ext_read_blocks(block, buf, 1);
}

static int32_t nvme_ext_write_blocks(int32_t block, const void* buf,
        uint32_t count) {
    uint32_t lba_size = nvme_lba_size();
    uint32_t fs_block = sd_get_block_size();
    uint64_t byte_off;

    if (block < 0 || lba_size == 0 || fs_block == 0)
        return -1;
    if (count == 0)
        return 0;
    byte_off = (uint64_t)_nvme_partition_start * lba_size +
            (uint64_t)(uint32_t)block * fs_block;
    return nvme_write_range(byte_off, buf, (uint64_t)count * fs_block) == 0 ? 0 : -1;
}

static int32_t nvme_ext_write_block(int32_t block, const void* buf) {
    return nvme_ext_write_blocks(block, buf, 1);
}

static int32_t nvme_ext_write_blocks_phys(int32_t block, const void* buf,
        uint32_t count, uint64_t buf_phys) {
    uint32_t lba_size = nvme_lba_size();
    uint32_t fs_block = sd_get_block_size();
    if (block < 0 || lba_size == 0 || fs_block == 0 ||
            fs_block % lba_size != 0 || count == 0)
        return -1;
    uint64_t sectors = (uint64_t)count * (fs_block / lba_size);
    uint64_t first = _nvme_partition_start + (uint64_t)(uint32_t)block *
            (fs_block / lba_size);
    if (sectors > 0xffffffffULL)
        return -1;
    return bsp_nvme_write_phys(first, buf, buf_phys, (uint32_t)sectors) ==
            (int32_t)sectors ? 0 : -1;
}

/* ext2/3/4 keep the superblock at byte offset 1024 of their volume, magic
 * (0xef53) at +56.  Partition starts are in device-LBA units; read the
 * 512-byte window around the superblock through the byte-addressed path so
 * this works for both 512-byte and 4K logical-block namespaces. */
static uint32_t nvme_sb_le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* probe result: 0 = not usable, 1 = legacy ext2/ext3 compatible,
 * 2 = ext4 compatible (needs extents/64bit/flex_bg/metadata_csum support) */
static int nvme_probe_ext3_magic(uint64_t start_lba) {
    uint8_t buf[SECTOR_SIZE];
    uint32_t lba_size = nvme_lba_size();
    if (lba_size == 0 || start_lba >= bsp_nvme_get_block_count() ||
            nvme_read_range(start_lba * lba_size + 1024, buf, SECTOR_SIZE) != 0)
        return 0;
    if (buf[56] == 0x53 && buf[57] == 0xef) {
        /* Match ext3_validate_super(): ext2/ext3/ext4 (extent/64bit/
         * flex_bg/metadata_csum) feature set accepted by this daemon;
         * partitions using unsupported features must not shadow a later
         * usable rootfs partition. */
        uint32_t log_bs = nvme_sb_le32(buf + 24);
        uint32_t compat = nvme_sb_le32(buf + 92);
        uint32_t incompat = nvme_sb_le32(buf + 96);
        uint32_t ro_compat = nvme_sb_le32(buf + 100);
        uint32_t inode_size = (uint32_t)buf[88] | ((uint32_t)buf[89] << 8);
        uint32_t desc_size = (uint32_t)buf[254] | ((uint32_t)buf[255] << 8);
        int is64 = (incompat & 0x80u) != 0;
        if (log_bs <= 2u &&
                (compat & ~0x1a3cu) == 0u &&
                (incompat & ~0x22c6u) == 0u &&
                (ro_compat & ~0x046bu) == 0u &&
                (inode_size == 0u || inode_size >= 128u) &&
                (is64 ? desc_size == 64u : (desc_size == 0u || desc_size == 32u))) {
            uint32_t ext4_incompat = 0x40u | 0x80u | 0x200u | 0x2000u;
            uint32_t ext4_ro = 0x8u | 0x20u | 0x40u | 0x400u;
            uint32_t ext4_compat = 0x200u | 0x800u | 0x1000u;
            int is_ext4 = (incompat & ext4_incompat) != 0 ||
                    (ro_compat & ext4_ro) != 0 ||
                    (compat & ext4_compat) != 0;
            return is_ext4 ? 2 : 1;
        }
        klog("sdfsd: nvme part lba=%llu ext super incompatible "
             "(compat=0x%x incompat=0x%x ro=0x%x)\n",
             (unsigned long long)start_lba,
             (unsigned)compat, (unsigned)incompat, (unsigned)ro_compat);
        return 0;
    }
    /* Diagnostics: name what occupies the partition so a missed rootfs
     * is visible in the boot log (boot signature / OEM name). */
    klog("sdfsd: nvme part lba=%llu not ext3 (sig=%02x%02x '%.4s')\n",
            (unsigned long long)start_lba,
            buf[510], buf[511], (const char*)buf + 3);
    return 0;
}

/* Pick an ext3-compatible partition on the NVMe disk: GPT entries in
 * table order, then MBR entries in table order, then a raw whole-disk ext
 * image (partition table absent).  Legacy ext2/ext3 partitions are preferred
 * over ext4 ones so a Linux ext4 root partition (e.g. Ubuntu p2) cannot
 * shadow a later ext3 EwokOS rootfs partition; an ext4 partition is used
 * when no legacy partition is present. */
static int nvme_find_first_ext3(uint64_t* start_lba) {
    uint8_t buf[SECTOR_SIZE];
    uint32_t lba_size = nvme_lba_size();
    uint64_t leg_first = 0, leg_last = 0, e4_first = 0, e4_last = 0;
    int leg_found = 0, e4_found = 0;

    if (lba_size < SECTOR_SIZE)
        return -1;

    /* GPT: header at device LBA 1. */
    if (nvme_read_range(lba_size, buf, SECTOR_SIZE) == 0 &&
            memcmp(buf, "EFI PART", 8) == 0) {
        uint64_t entry_lba = 0;
        uint32_t entry_count = 0;
        uint32_t entry_size = 0;
        uint64_t table_bytes;
        uint8_t* entries;

        /* GPT header fields are little-endian. */
        for (int i = 7; i >= 0; i--)
            entry_lba = (entry_lba << 8) | buf[72 + i];
        for (int i = 3; i >= 0; i--) {
            entry_count = (entry_count << 8) | buf[80 + i];
            entry_size = (entry_size << 8) | buf[84 + i];
        }
        if (entry_lba > 0 && entry_lba < bsp_nvme_get_block_count() &&
                entry_count != 0 && entry_count <= 4096 &&
                entry_size >= 128 && entry_size <= 4096) {
            table_bytes = (uint64_t)entry_count * entry_size;
            entries = (uint8_t*)malloc((size_t)table_bytes);
            if (entries != NULL) {
                if (nvme_read_range(entry_lba * lba_size, entries,
                        table_bytes) != 0) {
                    free(entries);
                    return -1;
                }
                for (uint32_t i = 0; i < entry_count; i++) {
                    const uint8_t* e = entries + (size_t)i * entry_size;
                    uint64_t first = 0, last = 0;
                    int used = 0;
                    for (int j = 0; j < 16; j++)
                        used |= e[j];
                    if (!used)
                        continue;
                    for (int j = 7; j >= 0; j--)
                        first = (first << 8) | e[32 + j];
                    if (first == 0)
                        continue;
                    int kind = nvme_probe_ext3_magic(first);
                    if (kind == 0)
                        continue;
                    for (int j = 7; j >= 0; j--)
                        last = (last << 8) | e[40 + j];
                    if (last < first)
                        last = first;
                    if (kind == 1 && !leg_found) {
                        leg_first = first;
                        leg_last = last;
                        leg_found = 1;
                    }
                    else if (kind == 2 && !e4_found) {
                        e4_first = first;
                        e4_last = last;
                        e4_found = 1;
                    }
                }
                free(entries);
                if (leg_found) {
                    *start_lba = leg_first;
                    _nvme_partition_end = leg_last;
                    return 0;
                }
                if (e4_found) {
                    *start_lba = e4_first;
                    _nvme_partition_end = e4_last;
                    return 0;
                }
                return -1; /* GPT present but no usable ext partition */
            }
        }
    }

    /* MBR: four entries in table order (GPT disks reach here only when
     * the entries table could not be read).  MBR LBA fields are counted in
     * 512-byte sectors even on 4Kn devices, so convert to device LBAs. */
    if (nvme_read_range(0, buf, SECTOR_SIZE) == 0 &&
            buf[510] == 0x55 && buf[511] == 0xaa) {
        uint32_t ratio = lba_size / SECTOR_SIZE;
        for (int i = 0; i < 4; i++) {
            const uint8_t* e = buf + 0x1be + i * 16;
            uint32_t first512 = 0;
            uint32_t count512 = 0;
            for (int j = 3; j >= 0; j--) {
                first512 = (first512 << 8) | e[8 + j];
                count512 = (count512 << 8) | e[12 + j];
            }
            if (first512 == 0 || first512 % ratio != 0)
                continue;
            uint64_t first = first512 / ratio;
            uint64_t count = count512 != 0 ?
                    ((uint64_t)count512 + ratio - 1) / ratio : 0;
            uint64_t last = count != 0 ? first + count - 1 : first;
            int kind = nvme_probe_ext3_magic(first);
            if (kind == 1 && !leg_found) {
                leg_first = first;
                leg_last = last;
                leg_found = 1;
            }
            else if (kind == 2 && !e4_found) {
                e4_first = first;
                e4_last = last;
                e4_found = 1;
            }
        }
        if (leg_found) {
            *start_lba = leg_first;
            _nvme_partition_end = leg_last;
            return 0;
        }
        if (e4_found) {
            *start_lba = e4_first;
            _nvme_partition_end = e4_last;
            return 0;
        }
    }

    /* No partition table matched: a raw ext image spanning the whole
     * namespace. */
    if (nvme_probe_ext3_magic(0) != 0) {
        uint64_t total = bsp_nvme_get_block_count();
        *start_lba = 0;
        _nvme_partition_end = total != 0 ? total - 1 : 0;
        return 0;
    }
    return -1;
}

/* Raw block access for the other partitions of the boot disk (ESP tools).
 * One request moves at most SDFSD_BLK_MAX_LBAS; the bsp serialises the
 * controller and bounds every command, so a worker never parks here. */
static int nvme_blk_cntl(int from_pid, int cmd, proto_t* in, proto_t* out) {
    uint32_t lba_size = nvme_lba_size();
    uint64_t total = bsp_nvme_get_block_count();

    if (cmd == SDFSD_CMD_BLK_INFO) {
        PF->addi(out, (int32_t)lba_size)->addi64(out, (int64_t)total)
          ->addi64(out, (int64_t)_nvme_partition_start)
          ->addi64(out, (int64_t)_nvme_partition_end);
        return 0;
    }

    procinfo_t pinfo;
    if (proc_info(from_pid, &pinfo) != 0 || pinfo.uid != 0)
        return -1;

    uint64_t lba = (uint64_t)proto_read_int64(in);
    uint32_t count = (uint32_t)proto_read_int(in);
    if (count == 0 || count > SDFSD_BLK_MAX_LBAS || lba_size == 0 ||
            lba >= total || count > total - lba)
        return -1;
    uint32_t bytes = count * lba_size;

    if (cmd == SDFSD_CMD_BLK_READ) {
        void* buf = malloc(bytes);
        if (buf == NULL)
            return -1;
        int ret = bsp_nvme_read(lba, buf, count) == (int32_t)count ? 0 : -1;
        if (ret == 0)
            PF->add(out, buf, bytes);
        free(buf);
        return ret;
    }
    if (cmd == SDFSD_CMD_BLK_WRITE) {
        int32_t sz = 0;
        const void* data = proto_read(in, &sz);
        if (data == NULL || sz != (int32_t)bytes)
            return -1;
        /* never let an ESP tool scribble over the live rootfs */
        if (lba <= _nvme_partition_end &&
                lba + count - 1 >= _nvme_partition_start)
            return -1;
        return bsp_nvme_write(lba, data, count) == (int32_t)count ? 0 : -1;
    }
    return -1;
}

static int32_t rootfs_read_block(int32_t block, void* buf) {
    if (_boot_mode)
        return bsp_bootfs_read_block(block, buf);
    if (_nvme_mode)
        return nvme_ext_read_block(block, buf);
    return _usb_mode ? usb_ext_read_block(block, buf) : sd_read(block, buf);
}

static int32_t rootfs_read_blocks(int32_t block, void* buf, uint32_t count) {
    if (_boot_mode)
        return bsp_bootfs_read_blocks(block, buf, count);
    if (_nvme_mode)
        return nvme_ext_read_blocks(block, buf, count);
    return _usb_mode ? usb_ext_read_blocks(block, buf, count) : sd_read_blocks(block, buf, count);
}

static int32_t rootfs_write_block(int32_t block, const void* buf) {
    if (_boot_mode)
        return bsp_bootfs_write_block(block, buf);
    if (_nvme_mode)
        return nvme_ext_write_block(block, buf);
    return _usb_mode ? usb_ext_write_block(block, buf) : sd_write(block, buf);
}

static int32_t rootfs_write_blocks(int32_t block, const void* buf, uint32_t count) {
    if (_boot_mode)
        return bsp_bootfs_write_blocks(block, buf, count);
    if (_nvme_mode)
        return nvme_ext_write_blocks(block, buf, count);
    return _usb_mode ? usb_ext_write_blocks(block, buf, count) : sd_write_blocks(block, buf, count);
}

static int32_t rootfs_flush(void) {
    if (_boot_mode)
        return 0;
    /* Make every journal commit durable: the polled queue completes
     * writes into the device's volatile cache, so a reset can still lose
     * or reorder them without this barrier. */
    if (_nvme_mode)
        return bsp_nvme_flush() == 0 ? 0 : -1;
    if (!_usb_mode)
        return sd_flush();
    proto_t in, out;
    PF->init(&in);
    PF->init(&out);
    int ret = dev_cntl_by_pid(_usb_dev_pid, USBMSC_CMD_FLUSH, &in, &out);
    PF->clear(&in);
    PF->clear(&out);
    return ret;
}

static inode_cache_t* inode_cache_find_by_node(ewokos_addr_t node) {
    inode_cache_t* entry = _inode_cache;

    while(entry != NULL) {
        if(entry->node == node)
            return entry;
        entry = entry->next;
    }
    return NULL;
}

static inode_cache_t* inode_cache_get(ext3_t* ext3, ewokos_addr_t node, uint32_t ino) {
    inode_cache_t* entry = inode_cache_find_by_node(node);

    if(entry != NULL) {
        if(entry->ino == ino)
            return entry;
        /* the node now names a different inode: the cached copy belongs
         * to a recycled inode number and must be reloaded */
        EXT3_INODE inode;
        if(ext3_node_by_ino(ext3, ino, &inode) != 0)
            return NULL;
        memcpy(&entry->inode, &inode, sizeof(EXT3_INODE));
        entry->ino = ino;
        entry->dirty = 0;
        return entry;
    }

    entry = (inode_cache_t*)calloc(1, sizeof(inode_cache_t));
    if(entry == NULL)
        return NULL;

    if(ext3_node_by_ino(ext3, ino, &entry->inode) != 0) {
        free(entry);
        return NULL;
    }

    entry->refs = 1;
    entry->node = node;
    entry->ino = ino;
    entry->next = _inode_cache;
    _inode_cache = entry;
    return entry;
}

/* Called once per file open: takes one driver-side reference. refresh!=0
 * (O_TRUNC just rewrote the on-disk inode) forces reloading the shared
 * state from the freshly truncated inode. */
static inode_cache_t* inode_cache_seed(ewokos_addr_t node, uint32_t ino, const EXT3_INODE* inode, int refresh) {
    inode_cache_t* entry = inode_cache_find_by_node(node);

    if(entry != NULL) {
        entry->refs++;
        if(refresh != 0 || entry->ino != ino) {
            memcpy(&entry->inode, inode, sizeof(EXT3_INODE));
            entry->ino = ino;
            entry->dirty = 0;
        }
        return entry;
    }

    entry = (inode_cache_t*)calloc(1, sizeof(inode_cache_t));
    if(entry == NULL)
        return NULL;
    entry->refs = 1;
    entry->node = node;
    entry->ino = ino;
    memcpy(&entry->inode, inode, sizeof(EXT3_INODE));
    entry->next = _inode_cache;
    _inode_cache = entry;
    return entry;
}

static int inode_cache_flush_entry(ext3_t* ext3, inode_cache_t* entry, fsinfo_t* info) {
    if(entry == NULL)
        return -1;

    if(entry->dirty != 0) {
        if(ext3_put_node(ext3, entry->ino, &entry->inode) != 0)
            return -1;
        entry->dirty = 0;
    }

    if(info != NULL)
        set_fsinfo_stat(&info->stat, &entry->inode);
    return 0;
}

static int inode_cache_flush(ext3_t* ext3, ewokos_addr_t node, fsinfo_t* info) {
    inode_cache_t* entry = inode_cache_find_by_node(node);

    if(entry == NULL)
        return 0;
    return inode_cache_flush_entry(ext3, entry, info);
}

static int inode_cache_sync_node(ext3_t* ext3, ewokos_addr_t node, fsinfo_t* info) {
    inode_cache_t* entry = inode_cache_find_by_node(node);

    if(entry == NULL)
        return 0;

    set_inode_stat(&info->stat, &entry->inode);
    entry->dirty = 1;
    return inode_cache_flush_entry(ext3, entry, info);
}

/* Close always flushes before dropping the reference, so an over-drop
 * (e.g. an inherited fd closed before its FS_CMD_DUP arrived) can at
 * worst force a reload from the just-persisted inode, never data loss. */
static void inode_cache_drop(ewokos_addr_t node) {
    inode_cache_t** pp = &_inode_cache;

    while(*pp != NULL) {
        inode_cache_t* entry = *pp;
        if(entry->node == node) {
            if(--entry->refs <= 0) {
                *pp = entry->next;
                free(entry);
            }
            return;
        }
        pp = &entry->next;
    }
}

static uint32_t dir_block_count(ext3_t* ext3, const EXT3_INODE* inode) {
    uint32_t block_size = ext3_block_size(ext3);
    if(inode->i_size == 0)
        return 0;
    return (inode->i_size + block_size - 1) / block_size;
}

static int32_t dirent_name_equals(const EXT3_DIR_T* dp, const char* name) {
    size_t len = strlen(name);
    return dp->name_len == len && memcmp(dp->name, name, len) == 0;
}

static int32_t dirent_type_to_fs(const EXT3_DIR_T* dp, const EXT3_INODE* inode) {
    if(dp->file_type == EXT3_FT_DIR || (inode->i_mode & 0xF000) == EXT3_S_IFDIR)
        return FS_TYPE_DIR;
    if(dp->file_type == EXT3_FT_FILE || (inode->i_mode & 0xF000) == EXT3_S_IFREG)
        return FS_TYPE_FILE;
    return FS_TYPE_UNKNOWN;
}

static void set_fsinfo_stat(node_stat_t* stat, EXT3_INODE* inode) {
    stat->atime = inode->i_atime;
    stat->ctime = inode->i_ctime;
    stat->mtime = inode->i_mtime;
    stat->gid = inode->i_gid;
    stat->uid = inode->i_uid;
    stat->links_count = inode->i_links_count;
    stat->mode = inode->i_mode;
    stat->size = ext3_inode_file_size(inode);
}

static void set_inode_stat(node_stat_t* stat, EXT3_INODE* inode) {
    inode->i_atime = stat->atime;
    inode->i_ctime = stat->ctime;
    inode->i_mtime = stat->mtime;
    inode->i_gid = stat->gid;
    inode->i_uid = stat->uid;
    /* i_links_count is owned by the fs (create/link/unlink/mkdir):
     * a generic stat update (chmod/chown) arrives with the VFS's
     * links_count, which vfsd never maintains (0) and was wiping the
     * real on-disk value (fsck: "deleted inode has zero dtime"). */
    //keep the on-disk file-type bits (S_IFDIR/S_IFREG): the VFS stat
    //mode only carries permissions, a plain chmod must not wipe them.
    inode->i_mode = (inode->i_mode & 0xF000) | (stat->mode & 0x0FFF);
    ext3_inode_set_file_size(inode, stat->size);
}

#define NEW_NODES_BATCH 64

/* Scan one directory's data blocks and collect its child entries.
 * Touches only the ext3 read path, safe under the shared fs lock.
 *
 * Returns 0 with *kids (always non-NULL, dispatcher frees it) and *num
 * on success, -1 if any directory block or child inode could not be
 * read.  A block read failure (NVMe/SD timeout) must fail the whole
 * listing: the old code silently skipped the block, and vfsd caches the
 * FS_CMD_KIDS reply as the directory's final content, so one transient
 * media error left the directory missing entries until reboot.  Only a
 * dangling inode number (corrupt dirent) is skipped. */
static int dir_collect_entries(ext3_t* ext3, EXT3_INODE* dir_inode,
        fsinfo_t** kids_out, uint32_t* num) {
    char *cp;
    EXT3_DIR_T  *dp;
    uint32_t block_size = ext3_block_size(ext3);
    uint32_t blocks = dir_block_count(ext3, dir_inode);
    char buf[EXT3_MAX_BLOCK_SIZE + 1];

    fsinfo_t* kids = NULL;
    uint32_t kid_num = 0;
    uint32_t kid_cap = 0;

    *kids_out = NULL;
    *num = 0;

    for(uint32_t lbk = 0; lbk < blocks; lbk++) {
        memset(buf, 0, sizeof(buf));
        int32_t rd = ext3_read_block(ext3, dir_inode, buf, (int32_t)block_size, (int32_t)(lbk * block_size));
        if(rd <= 0) {
            slog("sdfsd: dir block %u/%u read failed (%d), listing aborted\n",
                    lbk, blocks, rd);
            free(kids);
            return -1;
        }
        dp = (EXT3_DIR_T *)buf;
        cp = buf;

        while (cp < (buf + block_size)){
            if(dp->name_len == 0 || dp->rec_len < 12 ||
                    dp->rec_len < (uint16_t)(4 * ((8 + dp->name_len + 3) / 4)) ||
                    (cp + dp->rec_len) > (buf + block_size))
                break;

            if(dp->inode != 0 && !dirent_name_equals(dp, ".") && !dirent_name_equals(dp, "..")) {
                int32_t ino = dp->inode;
                EXT3_INODE ip_node;
                if(ino <= 0 || (uint32_t)ino > ext3->super.s_inodes_count) {
                    //corrupt dirent: nothing on the media to retry, skip it
                    slog("sdfsd: dirent '%.*s' ino %d out of range, skipped\n",
                            dp->name_len, dp->name, ino);
                } else if(ext3_node_by_ino(ext3, ino, &ip_node) != 0) {
                    slog("sdfsd: inode %d read failed, listing aborted\n", ino);
                    free(kids);
                    return -1;
                } else {
                    int32_t type = dirent_type_to_fs(dp, &ip_node);
                    if(type == FS_TYPE_DIR || type == FS_TYPE_FILE) {
                        if(kid_num >= kid_cap) { //grow geometrically, one realloc per entry is O(n^2)
                            kid_cap = (kid_cap == 0) ? 16 : (kid_cap * 2);
                            fsinfo_t* grown = realloc(kids, sizeof(fsinfo_t) * kid_cap);
                            if(grown == NULL) {
                                free(kids);
                                return -1;
                            }
                            kids = grown;
                        }
                        fsinfo_t* f = &kids[kid_num];
                        memset(f, 0, sizeof(fsinfo_t));
                        memcpy(f->name, dp->name, dp->name_len);
                        f->name[dp->name_len] = 0;
                        f->type = type;
                        f->data = (uint32_t)ino;
                        set_fsinfo_stat(&f->stat, &ip_node);
                        kid_num++;
                    }
                }
            }
            cp += dp->rec_len;
            dp = (EXT3_DIR_T *)cp;
        }
    }

    //empty directory: a non-NULL buffer tells the dispatcher "0 kids, OK"
    //(NULL means failure, see vdevice.h)
    if(kids == NULL) {
        kids = malloc(sizeof(fsinfo_t));
        if(kids == NULL)
            return -1;
    }
    *kids_out = kids;
    *num = kid_num;
    return 0;
}

/* Register collected children with vfsd. Issues synchronous IPC back
 * into vfsd: must run OUTSIDE _fs_lock (see locking model above). */
static void dir_publish_entries(fsinfo_t* kids, uint32_t num, ewokos_addr_t parent) {
    //only preload the first level under the mount root; deeper directories
    //are expanded lazily by vfsd through FS_CMD_KIDS.
    for(uint32_t off = 0; off < num; off += NEW_NODES_BATCH) {
        uint32_t n = num - off;
        if(n > NEW_NODES_BATCH)
            n = NEW_NODES_BATCH;
        if(vfs_new_nodes(&kids[off], n, parent) != 0) {
            //fall back to the one-by-one path (old vfsd)
            for(uint32_t j = 0; j < n; j++)
                vfs_new_node(&kids[off+j], parent, false, false);
        }
    }
}

static int sdext_mount(vdevice_t* dev, fsinfo_t* info, void* p) {
    (void)dev;
    ext3_t* ext3 = (ext3_t*)p;
    EXT3_INODE root_node;
    fsinfo_t* kids = NULL;
    uint32_t num = 0;

    fs_rdlock();
    info->state |= FS_STATE_KIDS_LOADED;
    int ret = ext3_node_by_fname(ext3, "/", &root_node);
    if(ret == 0)
        ret = dir_collect_entries(ext3, &root_node, &kids, &num);
    fs_unlock();
    klog("sdfsd: mount collect ret=%d kids=%u\n", ret, num);

    if(ret != 0)
        return -1;

    dir_publish_entries(kids, num, info->node);
    klog("sdfsd: mount published\n");
    free(kids);
    return 0;
}

static int sdext_create(vdevice_t* dev, int pid, fsinfo_t* info_to, fsinfo_t* info, void* p) {
    (void)dev;
    ext3_t* ext3 = (ext3_t*)p;
    int32_t ino_to = (int32_t)info_to->data;
    if(ino_to == 0) ino_to = 2;

    fs_wrlock();
    EXT3_INODE inode_to;
    if(ext3_node_by_ino(ext3, ino_to, &inode_to) != 0) {
        fs_unlock();
        return -1;
    }

    int ino = -1;
    if(FS_IS_TYPE(info->type, FS_TYPE_DIR))  {
        info->stat.size = ext3_block_size(ext3);
        ino = ext3_create_dir(ext3, ino_to, &inode_to, info->name, info->stat.uid, info->stat.gid, info->stat.mode);
    }
    else {
        info->stat.size = 0;
        ino = ext3_create_file(ext3, ino_to, &inode_to, info->name, info->stat.uid, info->stat.gid, info->stat.mode);
    }

    if(ino == -1) {
        fs_unlock();
        return -1;
    }
    /* journal the new dirent + inode + bitmap updates now: a crash
     * before the next commit must not lose the just-created entry.
     * A failed commit does not undo the create: the entry stays linked
     * in the cache and a later commit writes it out.  Returning an error
     * here would make the client drop its node, and the next create of
     * the same name would add a duplicate entry. */
    int ret = ext3_commit(ext3);
    fs_unlock();

    if(ret != 0)
        klog("sdfsd: create '%s': commit failed, kept for the next commit\n", info->name);
    info->data = ino;
    if(FS_IS_TYPE(info->type, FS_TYPE_DIR))
        info->state |= FS_STATE_KIDS_LOADED;
    return 0;
}

static int sdext_open(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info, int oflag, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;

    /* Only files carry driver-side per-open inode state; every file open
     * takes one cache reference (released by the matching FS_CMD_CLOSE)
     * so a writer fd's cached inode stays alive while other fds of the
     * same file come and go. */
    if(!FS_IS_TYPE(info->type, FS_TYPE_FILE))
        return 0;

    ext3_t* ext3 = (ext3_t*)p;

    if(ext3_is_readonly(ext3) &&
            ((oflag & (O_WRONLY | O_RDWR | O_TRUNC)) != 0)) {
        errno = EACCES;
        return -1;
    }

    int32_t ino = (int32_t)info->data;
    if(ino == 0) {
        errno = ENOENT;
        return -1;
    }

    fs_wrlock();
    EXT3_INODE inode;
    if(ext3_node_by_ino(ext3, ino, &inode) != 0) {
        fs_unlock();
        errno = ENOENT;
        return -1;
    }
    /* A node whose backing inode was already freed (unlinked while a VFS
     * reference outlived it, or left over from an interrupted remove) must
     * never be reopened: its inode number may already belong to another
     * file.  Refuse instead of truncating/attaching to a freed inode. */
    if((inode.i_mode & 0xF000) == 0 || inode.i_links_count == 0 ||
            inode.i_dtime != 0) {
        fs_unlock();
        errno = ENOENT;
        return -1;
    }

    if((oflag & O_TRUNC) != 0) {
        ra_invalidate();
        if(ext3_truncate(ext3, (uint32_t)ino, &inode) != 0) {
            fs_unlock();
            return -1;
        }
        /* the truncated state (freed blocks, zeroed size) must be
         * journaled before the file is handed out again */
        if(ext3_commit(ext3) != 0) {
            fs_unlock();
            return -1;
        }
        set_fsinfo_stat(&info->stat, &inode);
    }
    inode_cache_t* entry = inode_cache_seed(info->node, (uint32_t)ino, &inode, (oflag & O_TRUNC) != 0);
    fs_unlock();

    if(entry == NULL)
        return -1;
    return 0;
}

static int sdext_set(vdevice_t* dev, int from_pid, fsinfo_t* info, void* p) {
    (void)dev;
    (void)from_pid;
    ext3_t* ext3 = (ext3_t*)p;
    int32_t ino = (int32_t)info->data;
    if(ino == 0)
        return -1;

    fs_wrlock();
    if(inode_cache_find_by_node(info->node) != NULL) {
        int ret = inode_cache_sync_node(ext3, info->node, info);
        fs_unlock();
        return ret;
    }

    EXT3_INODE inode;
    if(ext3_node_by_ino(ext3, ino, &inode) != 0) {
        fs_unlock();
        return -1;
    }

    set_inode_stat(&info->stat, &inode);
    ext3_put_node(ext3, ino, &inode);
    (void)ext3_commit(ext3);
    fs_unlock();
    return 0;
}

static int sdext_get(vdevice_t* dev, int from_pid, const char* fname, fsinfo_t* info, void* p) {
    (void)dev;
    ext3_t* ext3 = (ext3_t*)p;

    fs_rdlock();
    EXT3_DIR_T dirp;
    uint32_t ino = ext3_ino_by_fname(ext3, fname, &dirp);
    if(ino <= 0) {
        fs_unlock();
        return -1;
    }

    EXT3_INODE inode;
    if(ext3_node_by_ino(ext3, ino, &inode) != 0) {
        fs_unlock();
        return -1;
    }

    memset(info, 0, sizeof(fsinfo_t));
    strcpy(info->name, dirp.name);
    info->type = dirent_type_to_fs(&dirp, &inode);
    info->data = (uint32_t)ino;
    set_fsinfo_stat(&info->stat, &inode);
    fs_unlock();
    return 0;
}

static fsinfo_t* sdext_kids(vdevice_t* dev, fsinfo_t* info_dir, uint32_t* num, void* p) {
    (void)dev;
    *num = 0;
    if(!FS_IS_TYPE(info_dir->type, FS_TYPE_DIR))
        return NULL;

    ext3_t* ext3 = (ext3_t*)p;
    int32_t ino_dir = (int32_t)info_dir->data;
    if(ino_dir == 0) ino_dir = 2;

    fs_rdlock();
    EXT3_INODE inode_dir;
    if(ext3_node_by_ino(ext3, ino_dir, &inode_dir) != 0) {
        fs_unlock();
        return NULL;
    }

    fsinfo_t* ret = NULL;
    if(dir_collect_entries(ext3, &inode_dir, &ret, num) != 0)
        ret = NULL;
    fs_unlock();
    return ret;
}

/* Sequential-read window.  One read() is one IPC, and a small one paid a
 * full device round trip, which held bulk reads near 230 MiB/s against a
 * 1448 MiB/s disk.  Fetch ahead and serve the following small requests from
 * RAM; the device then runs in the streaming regime it is fast in.  Readers
 * run in parallel under the shared fs lock, so the window has its own mutex;
 * lock order is fs lock -> window.
 *
 * Prefetch is adaptive: only a read continuing exactly at the window's end
 * grows the span (doubling from 64KB up to RA_CAP); any other miss fetches
 * just the requested bytes.  A fixed large prefetch on every miss turned a
 * random 4KB read into a full-window device fetch (~420ms on a Pi5 SD card
 * vs ~4ms direct), which stalled random-access guests like macemu.  The cap
 * stays modest because a miss prefetches while holding the fs lock, and
 * requests of 4MB+ already bypass the window as one streaming device read.
 *
 * A write drops the window only when it overlaps the cached range of the
 * same file; writes to other files or other ranges leave it intact.  Close
 * and unlink drop it unconditionally (they may commit or remove data). */
#define RA_CAP (8u * 1024 * 1024)
#define RA_GROW_MIN (64u * 1024)
static struct {
    char* buf;
    ewokos_addr_t buf_phys;
    int buf_dma;
    int32_t ino;
    off_t off;
    uint32_t len;
    uint32_t grow;
    pthread_mutex_t lock;
} _ra = { NULL, 0, 0, -1, 0, 0, 0, PTHREAD_MUTEX_INITIALIZER };

static void ra_invalidate(void) {
    pthread_mutex_lock(&_ra.lock);
    _ra.ino = -1;
    _ra.len = 0;
    _ra.grow = 0;
    pthread_mutex_unlock(&_ra.lock);
}

/* Drop the window only if [offset, offset+size) of this inode overlaps the
 * cached span; other writes cannot stale it. */
static void ra_invalidate_range(int32_t ino, off_t offset, int size) {
    pthread_mutex_lock(&_ra.lock);
    if(_ra.ino == ino && _ra.len > 0 &&
            offset < _ra.off + (off_t)_ra.len &&
            (off_t)size > _ra.off - offset) {
        _ra.ino = -1;
        _ra.len = 0;
        _ra.grow = 0;
    }
    pthread_mutex_unlock(&_ra.lock);
}

/* Caller holds the fs lock.  Returns bytes copied, or <=0 on error/EOF. */
static int ra_read(ext3_t* ext3, EXT3_INODE* inode, int32_t ino,
        char* dst, int size, off_t offset, off_t fsize) {
    /* A large request is already one big streaming device read, so the
     * window would only add a copy (16 MiB: 970 bypassed vs 800 windowed).
     * Smaller ones gain a lot from a large window (256 KiB: 594 vs 478 with
     * a 32 MiB window, 228 with none). */
    if(size >= 4194304)
        return ext3_read(ext3, inode, dst, size, offset);
    /* Random reads of a few hundred KiB (expert weights in kllm) used to
     * miss the single 8 MiB window every time, turning each 300 KiB pread
     * into an 8 MiB refill plus a global mutex stall.  Serve them as one
     * direct streaming read instead; tiny metadata/row reads still use the
     * window. */
    if(size >= (128 * 1024))
        return ext3_read(ext3, inode, dst, size, offset);
    pthread_mutex_lock(&_ra.lock);
    if(_ra.ino == ino && offset >= _ra.off &&
            (uint64_t)(offset - _ra.off) + (uint64_t)size <= _ra.len) {
        memcpy(dst, _ra.buf + (offset - _ra.off), (size_t)size);
        pthread_mutex_unlock(&_ra.lock);
        return size;
    }
    if(_ra.buf == NULL) {
        /* NVMe rootfs: keep the window in a DMA-cached buffer so the refill
         * goes through ext3_read_phys (zero-copy, PRP-list commands) instead
         * of bouncing through the NVMe driver's own bounce pages. Falls back
         * to malloc on non-NVMe backends or when the allocation fails. */
        if(_nvme_mode && ext3->read_blocks_phys != NULL) {
            ewokos_addr_t va = dma_alloc_cached(RA_CAP);
            if(va != 0) {
                _ra.buf = (char*)va;
                _ra.buf_phys = dma_phy_addr(va);
                _ra.buf_dma = 1;
            }
        }
        if(_ra.buf == NULL) {
            _ra.buf = malloc(RA_CAP);
            _ra.buf_dma = 0;
            _ra.buf_phys = 0;
        }
        if(_ra.buf == NULL) {
            pthread_mutex_unlock(&_ra.lock);
            return ext3_read(ext3, inode, dst, size, offset);
        }
    }
    /* A miss that continues the window is sequential: double the prefetch
     * span.  Any other miss (cold start, seek, random access) fetches only
     * what was asked, so a small random read stays one small device read. */
    uint32_t want;
    if(_ra.ino == ino && _ra.len > 0 && offset == _ra.off + (off_t)_ra.len) {
        _ra.grow = _ra.grow ? _ra.grow * 2 : RA_GROW_MIN;
        if(_ra.grow > RA_CAP)
            _ra.grow = RA_CAP;
        want = _ra.grow;
    }
    else {
        _ra.grow = 0;
        want = (uint32_t)size;
    }
    if((uint64_t)offset + want > (uint64_t)fsize)
        want = (uint32_t)((uint64_t)fsize - (uint64_t)offset);
    if(want < (uint32_t)size)
        want = (uint32_t)size;
    if((uint64_t)offset + want > (uint64_t)fsize)
        want = (uint32_t)((uint64_t)fsize - (uint64_t)offset);
    int got;
    if(_ra.buf_dma && ext3->read_blocks_phys != NULL) {
        /* The RA window is dma_alloc_cached(); invalidate stale/dirty CPU
         * lines before the device writes it (non-coherent DMA platforms). */
        sys_cache_op(_ra.buf, want, SYS_CACHE_OP_CLEAN_INVAL);
        got = ext3_read_phys(ext3, inode, _ra.buf, _ra.buf_phys,
                (int)want, offset);
    }
    else
        got = ext3_read(ext3, inode, _ra.buf, (int)want, offset);
    if(got <= 0) {
        _ra.ino = -1;
        _ra.len = 0;
        _ra.grow = 0;
        pthread_mutex_unlock(&_ra.lock);
        return got;
    }
    _ra.ino = ino;
    _ra.off = offset;
    _ra.len = (uint32_t)got;
    int take = size < got ? size : got;
    memcpy(dst, _ra.buf, (size_t)take);
    pthread_mutex_unlock(&_ra.lock);
    return take;
}

static int sdext_read_inner(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        void* buf, uint64_t buf_phys, int size, off_t offset, void* p) {
    (void)dev;

    ext3_t* ext3 = (ext3_t*)p;
    int32_t ino = (int32_t)info->data;
    if(ino == 0)
        ino = 2;

    fs_rdlock();
    EXT3_INODE inode;
    inode_cache_t* entry = inode_cache_find_by_node(info->node);
    if(entry != NULL)
        memcpy(&inode, &entry->inode, sizeof(EXT3_INODE));
    else if(ext3_node_by_ino(ext3, ino, &inode) != 0) {
        fs_unlock();
        return -1;
    }

    off_t file_size = (off_t)ext3_inode_file_size(&inode);
    off_t rsize = file_size - offset;
    if(rsize < 0)
        rsize = 0; /* reads at/ past EOF are end-of-file (0), not an error */
    if(rsize < size)
        size = (int)rsize;
    if(size < 0)
        size = -1;

    if(size > 0) {
        if(_boot_mode)
            size = ext3_read(ext3, &inode, buf, size, offset);
        else if(buf_phys != 0 && ext3->read_blocks_phys != NULL) {
            uint32_t fs_block = sd_get_block_size();
            if(fs_block != 0 &&
                    (((offset % (off_t)fs_block) != 0) ||
                     (size % (int)fs_block) != 0)) {
                /* No client VA here: an unaligned/partial block cannot be
                 * copied to the caller's DMA buffer from this process. Tell
                 * devcmd to retry through the normal buffered path. */
                fs_unlock();
                errno = EINVAL;
                return -1;
            }
            size = ext3_read_phys(ext3, &inode, buf, buf_phys, size, offset);
        }
        else
            size = ra_read(ext3, &inode, ino, buf, size, offset, file_size);
    }
    fs_unlock();
    return size;
}

static int sdext_read(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        void* buf, int size, off_t offset, void* p) {
    return sdext_read_inner(dev, fd, from_pid, info, buf, 0, size, offset, p);
}

static int sdext_read_phys(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        void* buf, uint64_t buf_phys, int size, off_t offset, void* p) {
    return sdext_read_inner(dev, fd, from_pid, info, buf, buf_phys, size, offset, p);
}


/* One lock-held write chunk.  The exclusive fs lock spans synchronous
 * device I/O inside ext3_write, so a single large write (scp uploads
 * arrive as 64KB+ bursts) used to block every rootfs reader for the
 * whole transfer -- seconds on a stalled SD/NVMe.  Splitting the write
 * into bounded chunks releases the lock between them so readers can
 * interleave; each chunk is equivalent to an independent write() call
 * (concurrent writers to the same file may interleave at chunk
 * boundaries, never mid-chunk).
 *
 * 32KB keeps slow SD backends fair, but caps NVMe file writes at QD1
 * small-command rate.  Machines with a fast pipelined block backend
 * override the cap via bsp_sdfsd_write_chunk() (orin.nano: 4MB, one
 * pipelined device write, ~1ms lock hold). */
#define SDFSD_WRITE_CHUNK_DEFAULT (32 * 1024)
extern uint32_t bsp_sdfsd_write_chunk(void) __attribute__((weak));

static uint32_t sdext_write_chunk_cap(void) {
    if(bsp_sdfsd_write_chunk != NULL) {
        uint32_t cap = bsp_sdfsd_write_chunk();
        if(cap >= SDFSD_WRITE_CHUNK_DEFAULT)
            return cap;
    }
    return SDFSD_WRITE_CHUNK_DEFAULT;
}

static int sdext_write(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        const void* buf, int size, off_t offset, void* p) {
    (void)dev;

    ext3_t* ext3 = (ext3_t*)p;
    int32_t ino = (int32_t)info->data;
    if(ino == 0)
        return -1;

    const char* src = (const char*)buf;
    int done = 0;
    int chunk_cap = (int)sdext_write_chunk_cap();
    while(done < size) {
        int chunk = size - done;
        if(chunk > chunk_cap)
            chunk = chunk_cap;

        fs_wrlock();
        ra_invalidate_range(ino, offset + done, chunk);
        inode_cache_t* entry = inode_cache_get(ext3, info->node, (uint32_t)ino);
        if(entry == NULL) {
            fs_unlock();
            break;
        }
        /* data goes straight to the card (ordered mode); the inode and any
         * indirect/bitmap updates are journaled by the next commit, which
         * flush/close issue (a crash then only loses the tail of the file,
         * never corrupts the fs) */
        int wr = ext3_write_ino(ext3, (uint32_t)ino, &entry->inode, src + done, chunk,
                offset + done);
        if(wr > 0) {
            entry->dirty = 1;
            done += wr;
            /* snapshot under the lock: after unlock a concurrent last
             * close may drop the cache entry */
            set_fsinfo_stat(&info->stat, &entry->inode);
        }
        fs_unlock();

        /* short write (media error mid-chunk): hand the retry decision
         * back to the caller instead of spinning on a broken device */
        if(wr < chunk)
            break;
    }
    return done;
}

/* Zero-copy write: buf_phys addresses the caller's DMA buffer; this process
 * never dereferences buf when it is NULL (client DMA).  Full-block runs go
 * straight to the device; shm-backed calls pass a valid buf and can fall
 * back to the virtual path for misaligned/sub-block tails. */
static int sdext_write_phys(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        const void* buf, uint64_t buf_phys, int size, off_t offset, void* p) {
    (void)dev;

    ext3_t* ext3 = (ext3_t*)p;
    int32_t ino = (int32_t)info->data;
    if(ino == 0)
        return -1;

    int done = 0;
    int chunk_cap = (int)sdext_write_chunk_cap();
    uint32_t block_size = ext3_block_size(ext3);
    while(done < size) {
        int chunk = size - done;
        if(chunk > chunk_cap)
            chunk = chunk_cap;

        fs_wrlock();
        ra_invalidate_range(ino, offset + done, chunk);
        inode_cache_t* entry = inode_cache_get(ext3, info->node, (uint32_t)ino);
        if(entry == NULL) {
            fs_unlock();
            break;
        }
        int wr;
        if(buf != NULL && block_size != 0 &&
                (((offset + done) % (off_t)block_size) != 0 ||
                 (chunk % (int)block_size) != 0)) {
            wr = ext3_write_ino(ext3, (uint32_t)ino, &entry->inode,
                    (const char*)buf + done, chunk, offset + done);
        }
        else {
            wr = ext3_write_phys_ino(ext3, (uint32_t)ino, &entry->inode,
                    (const char*)buf, buf_phys + (uint64_t)done, chunk, offset + done);
        }
        if(wr > 0) {
            entry->dirty = 1;
            done += wr;
            set_fsinfo_stat(&info->stat, &entry->inode);
        }
        fs_unlock();
        if(wr < chunk)
            break;
    }
    return done;
}

static int sdext_flush(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    ext3_t* ext3 = (ext3_t*)p;

    fs_wrlock();
    int ret = inode_cache_flush(ext3, info->node, info);
    if(ret == 0)
        ret = ext3_commit(ext3);
    fs_unlock();

    if(ret != 0)
        return -1;
    return rootfs_flush();
}

static int sdext_close(vdevice_t* dev, int fd, int from_pid, ewokos_addr_t node, fsinfo_t* info, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    ext3_t* ext3 = (ext3_t*)p;

    fs_wrlock();
    ra_invalidate();
    int ret = inode_cache_flush(ext3, node, info);
    if(ret == 0)
        ret = ext3_commit(ext3);
    if(ret == 0)
        inode_cache_drop(node);
    fs_unlock();

    if(ret != 0)
        return -1;
    return rootfs_flush();
}

/* fork() inheritance: vfsd sends FS_CMD_DUP per inherited fd, and each
 * such fd sends its own FS_CMD_CLOSE later — take the matching cache
 * reference here so the shared inode entry outlives every holder. */
static int sdext_dup(vdevice_t* dev, int from_fd, int from_pid, int dup_fd, int dup_pid,
        ewokos_addr_t node, fsinfo_t* fsinfo, void* p) {
    (void)dev;
    (void)from_fd;
    (void)from_pid;
    (void)dup_fd;
    (void)dup_pid;
    (void)fsinfo;
    (void)p;

    fs_wrlock();
    inode_cache_t* entry = inode_cache_find_by_node(node);
    if(entry != NULL)
        entry->refs++;
    fs_unlock();
    return 0;
}

static int sdext_unlink(vdevice_t* dev, fsinfo_t* info, const char* fname, void* p) {
    (void)dev;
    ext3_t* ext3 = (ext3_t*)p;

    /* ext3 has no orphan-list deferred delete: freeing the inode while a
     * VFS fd still holds a reference would let the inode number be reused
     * and silently attach the old fd/node to an unrelated new file.  Refuse
     * while open (leaving the disk entry intact so the caller can retry)
     * instead of deleting first and failing the vfsd removal afterwards. */
    int refs = 0;
    if(vfs_get_node_refs(info->node, &refs, NULL) == 0 && refs > 0) {
        errno = EBUSY;
        return -1;
    }

    fs_wrlock();
    ra_invalidate();
    /* fname is an absolute VFS path; strip the mount prefix so ext3
     * resolves it from its own root (which is the mount point). */
    const char* rel = fname;
    if(_sdfsd_mnt[1] != 0) {
        size_t mlen = strlen(_sdfsd_mnt);
        if(strncmp(fname, _sdfsd_mnt, mlen) == 0 &&
                (fname[mlen] == '/' || fname[mlen] == 0))
            rel = fname + mlen;
        if(rel[0] == 0)
            rel = "/";
    }
    bool existed = (ext3_ino_by_fname(ext3, rel, NULL) != 0);
    int ret = FS_IS_TYPE(info->type, FS_TYPE_DIR) ? ext3_rmdir(ext3, rel) : ext3_unlink(ext3, rel);
    bool stale = (ret != 0 && !existed);
    if(ret == 0) {
        /* best effort: the node must go away in vfsd regardless; on ext3
         * the removal is already durable in the journal once this commit
         * succeeds, so a crash cannot resurrect the entry */
        (void)ext3_commit(ext3);
    }
    if(ret == 0 || stale)
        inode_cache_drop(info->node);
    fs_unlock();

    if(ret != 0) {
        if(stale) {
            /* Stale VFS node: the on-disk entry is already gone (a previous
             * unlink removed it before vfsd refused to drop a still-open
             * node).  Drop the orphan node so a later lookup cannot resolve
             * it to a recycled inode. */
            return vfs_del_node(info->node);
        }
        errno = FS_IS_TYPE(info->type, FS_TYPE_DIR) ? ENOTEMPTY : EIO;
        return -1;
    }
    /* synchronous IPC back into vfsd: outside the lock */
    return vfs_del_node(info->node);
}

static int usb_wait_ready(void) {
    /* A Type-C MSC disk can need several port scans after VBUS and the
     * bridge's media have settled.  usbhostd keeps retrying failed MSC
     * enumeration in the background; keep the rootfs probe alive while that
     * retry reaches the ready state. */
    for (int i = 0; i < 120; i++) {
        proto_t in, out;
        PF->init(&in);
        PF->init(&out);
        int ret = dev_cntl_by_pid(_usb_dev_pid, USBMSC_CMD_INFO, &in, &out);
        PF->clear(&in);
        int ready = 0;
        if (ret == 0) {
            ready = proto_read_int(&out) == 1;
            (void)proto_read_int(&out); /* sector_count */
            (void)proto_read_int(&out); /* sector_size */
            int max_read = proto_read_int(&out);
            int max_write = proto_read_int(&out);
            if (ready && max_read > (int)USBMSC_MAX_SECTORS &&
                    max_read <= 4096) {
                _usb_max_sectors = (uint32_t)max_read;
                _usb_read_max = _usb_max_sectors;
            }
            if (ready && max_write > (int)USBMSC_MAX_SECTORS &&
                    max_write <= 4096) {
                _usb_write_max = (uint32_t)max_write;
            }
            else if (ready && max_write == 0 &&
                    _usb_max_sectors > USBMSC_MAX_SECTORS) {
                /* older backend exposing only the shared read/write limit */
                _usb_write_max = _usb_max_sectors;
            }
        }
        PF->clear(&out);
        if (ready)
            return 0;
        usleep(100000);
    }
    return -1;
}

static int sdext_dev_cntl(vdevice_t* dev, int from_pid, int cmd,
        proto_t* in, proto_t* out, void* p) {
    (void)dev; (void)from_pid; (void)in; (void)p;
    if (cmd >= SDFSD_CMD_BLK_INFO && cmd <= SDFSD_CMD_BLK_WRITE)
        return _nvme_mode ? nvme_blk_cntl(from_pid, cmd, in, out) : -1;
    if (cmd != USBFS_CMD_STATS)
        return -1;
    usbfs_stats_t stats;
    uint32_t* dst = (uint32_t*)&stats;
    uint32_t* src = (uint32_t*)&_io_stats;
    for (unsigned i = 0; i < sizeof(stats) / sizeof(uint32_t); i++)
        dst[i] = __atomic_load_n(&src[i], __ATOMIC_RELAXED);
    PF->add(out, &stats, sizeof(stats));
    return 0;
}

/* Machine-specific dev.cmd hook (e.g. NVMe power-policy reporting and
 * sleep/wake verbs).  bsp_sdfsd_cmd is a weak symbol - only machines
 * whose BSP defines it answer dev.cmd; every other machine resolves it
 * to NULL and declines, so the shared rootfs server needs no per-machine
 * conditional. */
extern char* bsp_sdfsd_cmd(int argc, char** argv) __attribute__((weak));
extern int bsp_bootfs_writable(void) __attribute__((weak));

/* Optional NVMe bring-up diagnostics: only machines whose driver retains
 * the last init checkpoint define these (weak, NULL elsewhere), so a
 * board whose console only shows the final error line still reports
 * where controller init died. */
extern int bsp_nvme_last_init_stage(void) __attribute__((weak));
extern uint32_t bsp_nvme_last_cc(void) __attribute__((weak));
extern uint32_t bsp_nvme_last_csts(void) __attribute__((weak));

static char* sdext_cmd(vdevice_t* dev, int from_pid, int argc,
        char** argv, void* p) {
    (void)dev; (void)from_pid; (void)p;
    if (bsp_sdfsd_cmd == NULL)
        return NULL;
    return bsp_sdfsd_cmd(argc, argv);
}

int main(int argc, char** argv) {
    const char* mount_point = "/";
    int sd_mode = 1;
    klog("sdfsd: main argc=%d arg1=%s\n", argc, argc > 1 ? argv[1] : "-");
    if((int16_t)getuid() > 0) {
        klog("this process can only loaded by root!\n");
        return -1;
    }

    if(argc >= 2 && strcmp(argv[1], "-b") == 0) {
        _boot_mode = 1;
        sd_mode = 0;
        mount_point = argc >= 3 ? argv[2] : "/boot";
        if (bsp_bootfs_map() != 0) {
            klog("sdfsd: boot initramfs unavailable!\n");
            return -1;
        }
    } else if(argc >= 2 && strcmp(argv[1], "-u") == 0) {
        const char* dev_path;
        fsinfo_t dev_info;
        sd_mode = 0;
        dev_path = argc >= 3 ? argv[2] : "/dev/usb0";
        mount_point = argc >= 4 ? argv[3] : "/";
        if(vfs_get_by_name(dev_path, &dev_info) != 0) {
            klog("sdfsd: usb dev %s not found!\n", dev_path);
            return -1;
        }
        _usb_dev_pid = dev_info.mount_pid;
        if(usb_wait_ready() != 0) {
            klog("sdfsd: usb device not ready!\n");
            return -1;
        }
        _usb_mode = 1;
        _usb_partition_start = get_rootfs_entry(usb_read_sector);
        klog("sdfsd: usb rootfs partition lba=%u\n", _usb_partition_start);
    }
    else if(argc >= 2 && strcmp(argv[1], "-n") == 0) {
        sd_mode = 0;
        mount_point = argc >= 3 ? argv[2] : "/";
        /* Controller bring-up consumes the /dev/pcie0 snapshot, so the
         * PCIe owner must already be running (init starts it before the
         * rootfs selection). */
        if(bsp_nvme_init() != 0) {
            if(bsp_nvme_last_init_stage != NULL)
                klog("sdfsd: nvme controller init failed! "
                        "stage=%d cc=0x%08x csts=0x%08x\n",
                        bsp_nvme_last_init_stage(), bsp_nvme_last_cc(),
                        bsp_nvme_last_csts());
            else
                klog("sdfsd: nvme controller init failed!\n");
            return -1;
        }
        _nvme_mode = 1;
        if(nvme_find_first_ext3(&_nvme_partition_start) != 0) {
            klog("sdfsd: no ext3 partition on the nvme disk!\n");
            return -1;
        }
        klog("sdfsd: nvme rootfs partition lba=%llu..%llu blocks=%llu lba_size=%u\n",
                (unsigned long long)_nvme_partition_start,
                (unsigned long long)_nvme_partition_end,
                (unsigned long long)bsp_nvme_get_block_count(),
                nvme_lba_size());
    }
    else if(bsp_sd_init() != 0) {
        klog("sdfsd: bsp_sd_init failed (sd_mode root)\n");
        return -1;
    }
    klog("sdfsd: backend ready sd_mode=%d nvme_mode=%d boot=%d\n",
            sd_mode, _nvme_mode, _boot_mode);

    /* classify the filesystem before mounting: ext3 is preferred and
     * checked first, plain ext2 is served in compatible mode */
    /* ext3_probe() is tied to the block-device helper and performs a device
     * probe before reading the superblock.  The boot image is already a
     * complete filesystem image in RAM, so initialize it directly instead
     * of probing the absent SD device. */
    int32_t probed = _boot_mode ? EXT3_PROBE_EXT3 : ext3_probe(rootfs_read_block);
    klog("sdfsd: ext3_probe ret=%d\n", probed);
    if(probed == EXT3_PROBE_NONE) {
        klog("sdfsd: no ext2/ext3 filesystem found on %s!\n",
                _boot_mode ? "boot initramfs" :
                (_nvme_mode ? "nvme disk" : (sd_mode ? "sd card" : "usb disk")));
        if(_boot_mode)
            bsp_bootfs_unmap();
        else if(sd_mode)
            sd_quit();
        return -1;
    }

    ext3_t ext3;
    /* Mount read-write; a damaged journal falls back to a read-only mount
     * below instead of being treated as an ext2 volume. */
    int boot_writable = _boot_mode && bsp_bootfs_writable != NULL &&
            bsp_bootfs_writable();
    int readonly = _boot_mode && !boot_writable;
    int32_t ret = (!_boot_mode || boot_writable) ?
            ext3_init_ex2(&ext3, rootfs_read_block, rootfs_read_blocks,
                    rootfs_write_block, rootfs_write_blocks,
                    _boot_mode ? NULL : rootfs_flush, SD_BUFFER_SIZE) :
            ext3_init_ro_ex2(&ext3, rootfs_read_block, rootfs_read_blocks,
                    rootfs_write_block, rootfs_write_blocks, NULL, SD_BUFFER_SIZE);
    klog("sdfsd: ext3_init ret=%d\n", ret);
    if(ret != 0) {
        if(ret == EXT3_ERR_JOURNAL) {
            klog("sdfsd: ext3 journal unusable (jbd=%d), run e2fsck!\n",
                    ext3.journal_error);
            /* A damaged journal must never be treated as an ext2 volume:
             * doing so can overwrite metadata while recovery is pending.
             * Keep the rootfs available read-only so init/login and the
             * raw-SD repair tools can still be used to repair it offline. */
            readonly = 1;
            ret = ext3_init_ro_ex2(&ext3, rootfs_read_block, rootfs_read_blocks,
                    rootfs_write_block, rootfs_write_blocks, NULL, SD_BUFFER_SIZE);
            if(ret == 0)
                klog("sdfsd: mounted read-only pending journal repair\n");
        }
        if(ret != 0) {
            if(_boot_mode)
                bsp_bootfs_unmap();
            else if(sd_mode)
                sd_quit();
            return -1;
        }
    }

    /*if(ext3_has_journal(&ext3)) {
        klog("ext3 (journal ino %u, %u txns / %u blocks recovered)\n",
                ext3.journal_ino, ext3.recovered_txns, ext3.recovered_blocks);
    }
    */

    vdevice_t dev;
    memset(&dev, 0, sizeof(vdevice_t));
    strcpy(dev.desc, _boot_mode ? "bootfs:ext3" :
            _nvme_mode ? "rootfs:nvme" :
            (ext3_has_journal(&ext3) ? "rootfs:ext3" : "rootfs:ext2"));
    dev.mount = sdext_mount;
    dev.read = sdext_read;
    if(_nvme_mode) {
        /* Uniform bsp_nvme contract: take the fast paths only where the
         * machine actually implements them, no machine #ifdefs here. */
        uint32_t caps = bsp_nvme_caps();
        if(caps & BSP_NVME_CAP_PHYS) {
            ext3.read_blocks_phys = nvme_ext_read_blocks_phys;
            dev.read_phys = sdext_read_phys;
            if(!readonly) {
                ext3.write_blocks_phys = nvme_ext_write_blocks_phys;
                dev.write_phys = sdext_write_phys;
            }
        }
        if(caps & BSP_NVME_CAP_SG) {
            extern uint32_t bsp_sdfsd_ind_cache_entries(void) __attribute__((weak));
            if(bsp_sdfsd_ind_cache_entries != NULL)
                ext3_set_ind_cache_entries(bsp_sdfsd_ind_cache_entries());
            ext3.read_runs_phys = nvme_ext_read_runs_phys;
            dev.read_phys = sdext_read_phys;
            _meta_bounce = (char*)dma_alloc_cached(META_BOUNCE_BLOCKS * sd_get_block_size());
            if (_meta_bounce != NULL) {
                _meta_bounce_phys = dma_phy_addr((ewokos_addr_t)_meta_bounce);
                ext3.read_scatter = nvme_ext_read_scatter;
            }
        }
    }
    dev.dev_cntl = sdext_dev_cntl;
    dev.cmd = sdext_cmd;
    dev.write = readonly ? NULL : sdext_write;
    dev.create = readonly ? NULL : sdext_create;
    dev.open = sdext_open;
    dev.dup = sdext_dup;
    dev.close = sdext_close;
    dev.flush = readonly ? NULL : sdext_flush;
    dev.set = readonly ? NULL : sdext_set;
    dev.get = sdext_get;
    dev.kids = sdext_kids;
    dev.unlink = readonly ? NULL : sdext_unlink;

    dev.extra_data = &ext3;

    /* init the fs lock while still single-threaded, before any IPC
     * worker can exist; multi_task serves each request in its own
     * kernel-spawned thread, the rwlock keeps writes exclusive */
    pthread_rwlock_init(&_fs_lock, NULL);
    _sdfsd_mnt = mount_point;
    klog("sdfsd: entering device_run mnt=%s\n", mount_point);
    device_run(&dev, mount_point, FS_TYPE_DIR, 0777, true);
    klog("sdfsd: device_run returned\n");
    ext3_quit(&ext3);
    if(_boot_mode)
        bsp_bootfs_unmap();
    else if(sd_mode)
        sd_quit();
    return 0;
}
