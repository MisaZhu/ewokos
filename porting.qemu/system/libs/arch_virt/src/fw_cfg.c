#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <ewoksys/mmio.h>
#include <ewoksys/proc.h>
#include <arch/virt/dma.h>

#define BE16(x) __builtin_bswap16(x)
#define BE64(x) __builtin_bswap64(x)
#define BE32(x) __builtin_bswap32(x)

/* Safety-net bound on the fw_cfg DMA completion poll. QEMU completes the
 * transfer synchronously, so the loop exits on the first test; this only
 * stops a wedged device from hanging the boot forever. */
#define FW_CFG_DMA_SPIN_LIMIT 10000000

#define fw_cfg_base ((uint8_t*)(_mmio_base + 0x1020000))
#define selector_register ((uint16_t*)(fw_cfg_base + 8))
#define data_register ((uint64_t*)(fw_cfg_base + 0))
#define dma_address ((uint64_t*)(fw_cfg_base + 16))

struct fw_dma_access {
    volatile uint32_t control;
    uint32_t length;
    uint64_t address;
}__attribute__((packed));

struct fw_file {
    uint32_t size;
    uint16_t select;
    uint16_t reserved;
    char path[56];
}__attribute__((packed));

struct fw_dir {
    uint32_t count;
    struct fw_file files[128];
}__attribute__((packed));

static struct fw_cfg_t{
    struct fw_dma_access dma;
    struct fw_dir dirs;
    uint8_t buffer[256];
}*fw_cfg_vaddr, *fw_cfg_paddr;

void fw_cfg_write_selector(uint16_t selector) {
    *selector_register = BE16(selector);
}

uint64_t fw_cfg_read_data() {
    return *data_register;
}

static int fw_cfg_dma_transfer(void* address, uint32_t length, uint32_t control) {
    fw_cfg_vaddr->dma.control = BE32(control);
    fw_cfg_vaddr->dma.address = BE64((uint64_t)address);
    fw_cfg_vaddr->dma.length = BE32(length);

    __sync_synchronize();
    *(volatile uint64_t*)dma_address = BE64((uintptr_t)&fw_cfg_paddr->dma);
    /* Per the QEMU fw_cfg DMA spec the device clears the control command bits
     * (leaving 0, or ERROR bit 0 which the ~0x01 mask ignores) before the
     * guest re-reads, so this normally exits on the first test. Poll tightly
     * like U-Boot's fw_cfg_dma_transfer(): sched_yield() would add a scheduler
     * round-trip to a sub-microsecond op and usleep() would park a whole tick.
     * Bounded so a wedged device cannot hang the boot. */
    uint32_t spins = 0;
    while (BE32(fw_cfg_vaddr->dma.control) & ~0x01) {
        if (++spins > FW_CFG_DMA_SPIN_LIMIT)
            return -1;
    }
    __sync_synchronize();
    return fw_cfg_vaddr->dma.control == 0 ? 0 : -1;
}

struct fw_file *fw_file_get(const char* path) {
    struct fw_dir *dir = &fw_cfg_vaddr->dirs;
    int count = BE32(dir->count);

    for (int i = 0; i < count; i++) {
        struct fw_file* file = &dir->files[i];
        if (strcmp(path, file->path) == 0) {
            return file;
        }
    }
    return NULL;
}

int fw_init(void) {
    if(fw_cfg_vaddr)
        return 0;
    struct fw_cfg_t* v = dma_user_alloc(sizeof(*v));
    if(!v)
        return -1;
    fw_cfg_paddr = dma_user_phy(v);
    fw_cfg_vaddr = v;
    /* Read the big-endian count, then rewind and fetch exactly that
       many records. Never DMA past the file table into the payload. */
    uint32_t read_dir = (0x19u << 16) | 0x08 | 0x02;
    if(fw_cfg_dma_transfer(&fw_cfg_paddr->dirs, 4, read_dir) == 0) {
        uint32_t count = BE32(v->dirs.count);
        if(count <= sizeof(v->dirs.files)/sizeof(v->dirs.files[0]) &&
                fw_cfg_dma_transfer(&fw_cfg_paddr->dirs,
                    4 + count*sizeof(struct fw_file), read_dir) == 0 &&
                BE32(v->dirs.count) == count)
            return 0;
    }
    fw_cfg_vaddr = NULL;
    return -1;
}

int fw_set_cfg(const char* path, void* cfg, int len) {
    struct fw_file* f = fw_file_get(path);
    if(!f || len < 0 || (size_t)len > sizeof(fw_cfg_vaddr->buffer) ||
            (uint32_t)len > BE32(f->size))
        return -1;
    memcpy(fw_cfg_vaddr->buffer, cfg, len);
    uint32_t write = ((uint32_t)BE16(f->select) << 16) | 0x08 | 0x10;
    return fw_cfg_dma_transfer(fw_cfg_paddr->buffer, len, write);
}
