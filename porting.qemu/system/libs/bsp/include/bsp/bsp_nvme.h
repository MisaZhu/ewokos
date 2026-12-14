#ifndef BSP_NVME_H
#define BSP_NVME_H

#include <stdint.h>

/*
 * Shared BSP NVMe block API (same contract on every machine, so generic
 * consumers like sdfsd compile unchanged).  This machine has no NVMe
 * controller: bsp_nvme_init() always fails and the block ops below are
 * unreachable no-op stubs.
 */

/* Initialise the NVMe controller.  Returns 0 on success, negative when
 * the platform has no NVMe backend. */
int bsp_nvme_init(void);

/* Read count blocks starting at start_lba into buf.
 * Returns the number of blocks read, or negative on error. */
int32_t bsp_nvme_read(uint64_t start_lba, void* buf, uint32_t count);

/* Write count blocks starting at start_lba from buf.
 * Returns the number of blocks written, or negative on error. */
int32_t bsp_nvme_write(uint64_t start_lba, const void* buf, uint32_t count);

/* Total number of addressable LBA blocks (valid after init). */
uint64_t bsp_nvme_get_block_count(void);

/* Block size in bytes (valid after init). */
uint32_t bsp_nvme_get_block_size(void);

/* Flush the device's volatile write cache.  Returns 0 on success. */
int32_t bsp_nvme_flush(void);

/* ---- zero-copy / scattered read: uniform bsp_nvme contract ----
 * A machine whose controller cannot fill a caller DMA buffer directly
 * returns -1 here and reports no capability bits, so generic consumers
 * (sdfsd) fall back to the ordinary bsp_nvme_read() path at runtime.
 * No consumer needs machine-specific #ifdefs. */
#define BSP_NVME_CAP_PHYS 0x1u
#define BSP_NVME_CAP_SG   0x2u

/* One extent: a whole number of blocks landing in a physically contiguous,
 * page-aligned, DMA-reachable caller buffer. */
typedef struct {
	uint64_t start_lba;
	uint64_t buf_phys;
	uint64_t bytes;
} bsp_nvme_sg_t;

/* Read into a caller DMA buffer with no bounce copy.
 * Returns count, or negative on error / unsupported. */
int32_t bsp_nvme_read_phys(uint64_t start_lba, void *buf, uint64_t buf_phys,
		uint32_t count);

/* Write from a caller DMA buffer with no bounce copy.
 * Returns count, or negative on error / unsupported. */
int32_t bsp_nvme_write_phys(uint64_t start_lba, const void *buf,
		uint64_t buf_phys, uint32_t count);

/* Read several extents keeping the device pipeline full across their
 * boundaries.  Returns total bytes read, or negative on error / unsupported. */
int32_t bsp_nvme_read_sg(const bsp_nvme_sg_t *segs, uint32_t nseg);

/* Bitwise BSP_NVME_CAP_*: which of the above this machine implements. */
uint32_t bsp_nvme_caps(void);

#endif