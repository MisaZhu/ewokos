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

/* Zero-copy / scattered read: not implemented on this machine.  Reporting no
 * capability bits makes generic consumers use the ordinary read path. */
int32_t bsp_nvme_read_phys(uint64_t start_lba, void* buf, uint64_t buf_phys,
		uint32_t count) {
    (void)start_lba; (void)buf; (void)buf_phys; (void)count;
    return -1;
}

int32_t bsp_nvme_write_phys(uint64_t start_lba, const void* buf,
		uint64_t buf_phys, uint32_t count) {
    (void)start_lba; (void)buf; (void)buf_phys; (void)count;
    return -1;
}

int32_t bsp_nvme_read_sg(const bsp_nvme_sg_t* segs, uint32_t nseg) {
    (void)segs; (void)nseg;
    return -1;
}

uint32_t bsp_nvme_caps(void) {
    return 0;
}