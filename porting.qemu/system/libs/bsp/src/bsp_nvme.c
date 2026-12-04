/* bsp_nvme.c: this machine has no NVMe controller - no-op stub so the
   shared sdfsd links (bsp_nvme contract).  bsp_nvme_init() always fails,
   so "sdfsd -n" exits with "nvme controller init failed". */
#include <bsp/bsp_nvme.h>

int bsp_nvme_init(void) {
    return -1;
}

int32_t bsp_nvme_read(uint64_t start_lba, void* buf, uint32_t count) {
    (void)start_lba;
    (void)buf;
    (void)count;
    return -1;
}

int32_t bsp_nvme_write(uint64_t start_lba, const void* buf, uint32_t count) {
    (void)start_lba;
    (void)buf;
    (void)count;
    return -1;
}

uint64_t bsp_nvme_get_block_count(void) {
    return 0;
}

uint32_t bsp_nvme_get_block_size(void) {
    return 0;
}

int32_t bsp_nvme_flush(void) {
    return 0;
}