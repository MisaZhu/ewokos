#include <string.h>
#include <arch/virt/framebuffer.h>
#include <arch/virt/fw_cfg.h>
#include <ewoksys/dma.h>
#include <ewoksys/mmio.h>
#include <ewoksys/kernel_tic.h>
#include <unistd.h>

/* ramfb has no page-release interrupt. Pace reuse at most once per
 * nominal 60 Hz refresh. This is not a host vblank acknowledgement. */
#define RETIRE_MS 17
#define ALIGN_UP(x, alignment) (((x) + alignment - 1) & ~(alignment - 1))

static disp_info_t _fb_info;

struct fb_cfg {
    uint64_t address;
    uint32_t fourcc; 
    uint32_t flags;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
} __attribute__((packed));

static ewokos_addr_t pages[2];
static uint32_t capacity;
static unsigned front;
static uint64_t published;

static int present(unsigned index) {
    ewokos_addr_t phy = dma_phy_addr(pages[index]);
    if(!phy)
        return -1;
    struct fb_cfg cfg = {
        BE64(phy), BE32(0x34325258), 0,
        BE32(_fb_info.width), BE32(_fb_info.height), BE32(_fb_info.pitch)
    };
    if(fw_set_cfg("etc/ramfb", &cfg, sizeof(cfg)) < 0)
        return -1;
    front = index;
    published = kernel_tic_ms(NULL);
    return 0;
}

int32_t virt_fb_init(uint32_t w, uint32_t h, uint32_t dep) {
    if(!w || !h || w > 8192 || h > 8192 ||
            (!capacity && (mmio_map_offset(0x01020000, 0x1000) == 0 || fw_init() < 0)))
        return -1;
    uint32_t bytes = ALIGN_UP(w*h*4, 4096);
    if(bytes > capacity) {
        if(capacity) return -1;
        pages[0] = dma_alloc(bytes);
        if(!pages[0]) return -1;
        /* If a second contiguous page is unavailable keep single scanout. */
        pages[1] = dma_alloc(bytes);
        capacity = bytes;
    }
    /* No stable physical scanout address: disable displayd's direct G2D
       path. Its shared canvas holds a complete frame even for rect updates. */
    _fb_info = (disp_info_t){
        .width=w, .vwidth=w, .height=h, .vheight=h, .depth=32,
        .pitch=w*4, .size=w*h*4, .size_max=capacity, .pointer=pages[0]
    };
    return present(front);
}

uint32_t virt_fb_publish(const void* src, uint32_t size) {
    if(!src || size != _fb_info.size) return 0;
    unsigned back = pages[1] ? front ^ 1 : front;
    /* fw_cfg completion publishes a surface; the host consumes it on
       display refresh, not at the MMIO write itself. */
    uint64_t elapsed = kernel_tic_ms(NULL) - published;
    if(pages[1] && elapsed < RETIRE_MS)
        usleep((RETIRE_MS-elapsed)*1000);
    memcpy((void*)pages[back], src, size);
    if(pages[1] && present(back) < 0) return 0;
    return size;
}

disp_info_t* virt_get_fbinfo(void) {
    return &_fb_info;
}
