#ifndef VIRT_PLATFORM_H
#define VIRT_PLATFORM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VIRT_RAM_BASE        0x40000000ULL
#define VIRT_KERNEL_PHYS     0x40080000ULL
#define VIRT_BOOTINFO_PHYS   0x40070000ULL
#define VIRT_BOOTINFO_SIZE   0x10000ULL
#define VIRT_KERNEL_RESERVE  (4ULL * 1024 * 1024)
#define VIRT_MAX_RESV        32

#define VIRT_BOOTINFO_MAGIC   0x56495254u
#define VIRT_BOOTINFO_VERSION 1
#define VIRT_RD_FLAG_BOOT_ONLY (1u << 0)

#define VIRT_BOOT_SOURCE_UNKNOWN 0u
#define VIRT_BOOT_SOURCE_SD      1u
#define VIRT_BOOT_SOURCE_USB     2u
#define VIRT_BOOT_SOURCE_NVME    3u
#define VIRT_BOOT_SOURCE_NET     4u

typedef struct {
    uint64_t base;
    uint64_t size;
} virt_resv_t;

typedef struct {
    uint32_t type;
    uint32_t pad;
    uint64_t phys_start;
    uint64_t virt_start;
    uint64_t pages;
    uint64_t attr;
} virt_efi_memdesc_t;

#define VIRT_MEM_USABLE(t) \
    ((t) == 1 || (t) == 2 || (t) == 3 || (t) == 4 || \
     (t) == 7 || (t) == 13)

typedef struct {
    uint32_t magic;
    uint32_t version;

    uint64_t ram_base;
    uint64_t ram_size;

    uint64_t fb_addr;
    uint32_t fb_width;
    uint32_t fb_height;
    uint32_t fb_pitch;
    uint32_t fb_bpp;
    uint32_t fb_format;
    uint32_t _pad_fb;

    uint64_t rd_base;
    uint64_t rd_size;
    uint32_t rd_flags;
    uint32_t boot_source;

    uint64_t kernel_phys;
    uint64_t kernel_size;

    uint64_t memmap_addr;
    uint32_t memmap_count;
    uint32_t memmap_dsize;

    uint32_t resv_count;
    uint32_t serial_flags;
    virt_resv_t resv[VIRT_MAX_RESV];

    uint64_t dtb_addr;
    uint64_t dtb_size;
    char model[32];
} virt_bootinfo_t;

typedef struct {
    uint32_t size;
    uint32_t flags;
    uint64_t phy_base;
    uint32_t boot_source;
    uint32_t _pad;
} virt_rd_info_t;

typedef struct {
    virt_rd_info_t rd;
} virt_platform_data_t;

#ifdef __cplusplus
}
#endif

#endif
