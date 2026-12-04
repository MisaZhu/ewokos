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

#endif