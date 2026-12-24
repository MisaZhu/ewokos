#include <sd/sd.h>
#include <bsp/bsp_sd.h>
#include <bsp/bsp_bootfs.h>
#include <string.h>
#include <unistd.h>
#include <ext3/ext3fs.h>
#include <ext2/ext2fs.h>

#define SD_BUFFER_SIZE (1024*1024*8)

static int32_t ext_sd_read_blocks(int32_t block, void* buf, uint32_t count) {
    return sd_read_blocks(block, buf, count);
}

/* Firmware boot-initramfs reader through this machine's bsp_bootfs
 * backend (see <bsp/bsp_bootfs.h>): bsp_bootfs_map() fails on platforms
 * without a boot image, so read_fs() falls through to the SD path.  The
 * returned file is heap-owned; the firmware image is only a source for
 * this read and must not remain mapped into a process that may later
 * exec a persistent-rootfs daemon. */
static void* read_bootfs(const char* fname, off_t* size) {
    ext3_t ext3;
    void* ret;
    int32_t init_ret;
    if (bsp_bootfs_map() != 0)
        return NULL;
    init_ret = ext3_init_ro_ex2(&ext3, bsp_bootfs_read_block,
            NULL, bsp_bootfs_write_block, NULL, NULL, SD_BUFFER_SIZE);
    if (init_ret != 0) {
        bsp_bootfs_unmap();
        return NULL;
    }
    ret = ext3_readfile(&ext3, fname, size);
    ext3_quit(&ext3);
    bsp_bootfs_unmap();
    return ret;
}

/* ext2 path: reads ext3 volumes as ext2 (no journal replay).  Only reached
 * when there is no journal or it is unusable, so a damaged log still boots
 * off the last checkpointed view instead of dead-ending. */
static void* read_ext2(const char* fname, off_t* size) {
    ext2_t ext2;
    int32_t r = ext2_init_ex(&ext2, sd_read, ext_sd_read_blocks, NULL, SD_BUFFER_SIZE);
    if(r != 0)
        return NULL;
    int32_t sz;
    void* ret = ext2_readfile(&ext2, fname, &sz);
    if(ret != NULL && size != NULL)
        *size = sz;
    ext2_quit(&ext2);
    return ret;
}

/* ext3 path: replay the journal before reading.  ext3_commit checkpoints
 * immediately, so a power cut between publishing a transaction and writing
 * its blocks home leaves the on-disk view stale -- a /sbin binary written
 * just before the cut is then simply absent, and init cannot load core.
 * Replay records no mount, so the daemon that takes the rootfs later still
 * sees the unclean filesystem it expects. */
static void* read_ext3(const char* fname, off_t* size) {
    ext3_t ext3;
    if(ext3_init_ro_ex2(&ext3, sd_read, ext_sd_read_blocks,
            sd_write, sd_write_blocks, sd_flush, SD_BUFFER_SIZE) != 0)
        return NULL;
    if(ext3_recover_ro(&ext3) != 0) {
        ext3_quit(&ext3);
        return NULL;
    }
    void* ret = ext3_readfile(&ext3, fname, size);
    ext3_quit(&ext3);
    return ret;
}

/* same contract as the kernel's read_fs: probe the partition and use the
 * matching reader (ext3 preferred when a usable journal is present) */
void* read_fs(const char* fname, off_t* size) {
    void* boot = read_bootfs(fname, size);
    if (boot != NULL) {
        return boot;
    }
    if (bsp_sd_init() != 0)
        return NULL;
    void* ret = read_ext3(fname, size);
    if (ret == NULL)
        ret = read_ext2(fname, size);
    /* A bootstrap reader is short-lived. Hand the controller back
     * before another loader or the persistent filesystem takes over. */
    sd_quit();
    return ret;
}