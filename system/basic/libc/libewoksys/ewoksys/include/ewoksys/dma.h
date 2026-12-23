#ifndef DMA_H
#define DMA_H

#include <stdint.h>
#include <stdbool.h>
#include <ewoksys/ewokdef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* DMA buffers are always Non-Cacheable: CPU writes land straight in DRAM
 * and the device sees them without any cache maintenance. Allocations come
 * from the single dynamic sys_dma pool. */
ewokos_addr_t dma_alloc(uint32_t size);
/* Same pool and physical contiguity, but mapped Write-Back so the CPU reads
 * device-written data at cached speed.  The caller owns cache coherency:
 * invalidate the range before a device write, clean it after a CPU write. */
ewokos_addr_t dma_alloc_cached(uint32_t size);
void     dma_free(ewokos_addr_t vaddr);
ewokos_addr_t dma_phy_addr(ewokos_addr_t vaddr);
/* 1 when [va,va+size) lies inside a dma_alloc_cached() or registered
 * external buffer this process owns; *phys then holds its DMA address. */
int dma_range_cached(ewokos_addr_t va, uint32_t size, ewokos_addr_t* phys);
/* Register a caller-owned VA range linearly backed by phys, so vfs_pread_dma()
 * can DMA directly into it (zero-copy reads). */
int dma_register_external(ewokos_addr_t va, ewokos_addr_t phys, uint32_t size);
void dma_unregister_external(ewokos_addr_t va);


#ifdef __cplusplus
}
#endif

#endif
