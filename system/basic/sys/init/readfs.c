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

/* ext2 path: reads ext3 volumes as ext2 (no journal replay), matching the
 * kernel boot reader's behavior; avoids the full ext3 journal recovery that
 * fails on the SD PIO path. */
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

/* same contract as the kernel's read_fs: probe the partition and use the
 * matching reader (ext3 preferred when a usable journal is present) */
void* read_fs(const char* fname, off_t* size) {
    void* boot = read_bootfs(fname, size);
    if (boot != NULL)
        return boot;
    if (bsp_sd_init() != 0)
        return NULL;
    return read_ext2(fname, size);
}