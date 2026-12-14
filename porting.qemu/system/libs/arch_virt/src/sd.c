#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <ewoksys/syscall.h>
#include <ewoksys/klog.h>
#include <sysinfo.h>
#include <ewoksys/mmio.h>
#include <arch/virt/sd.h>
#include <arch/virt/virtio.h>

virtio_dev_t dev;

int32_t virt_sd_init(void) {
    /* virtio_get() maps the virtio-mmio region itself (narrowed) */
    dev = virtio_get(VIRTIO_ID_BLOCK);
    if (!dev) {
        klog("virt_sd: virtio_get(BLOCK) failed\n");
        return -1;
    }
    if (virtio_init(dev, (1u << 9)) != 0) {
        klog("virt_sd: virtio_init failed\n");
        return -1;
    }
    return 0;
}

int32_t virt_sd_read_sector(int32_t sector, void* buf) {
    return virt_sd_read_blocks(sector, buf, 1);
}

int32_t virt_sd_write_sector(int32_t sector, const void* buf) {
    return virt_sd_write_blocks(sector, buf, 1);
}

int32_t virt_sd_read_blocks(int32_t sector, void* buf, uint32_t count) {
    return virtio_blk_transfer(dev, sector, buf, count, 0);
}

int32_t virt_sd_write_blocks(int32_t sector, const void* buf, uint32_t count) {
    return virtio_blk_transfer(dev, sector, (void*)buf, count, 1);
}

int32_t virt_sd_flush(void) {
        return virtio_blk_flush(dev);
}
