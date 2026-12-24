#include <string.h>
#include <arch/virt/framebuffer.h>
#include <arch/virt/fw_cfg.h>
#include <ewoksys/dma.h>
#include <ewoksys/mmio.h>
#include <ewoksys/kernel_tic.h>
#include <unistd.h>
#ifdef VIRT_RAMFB_TRACE
#include <ewoksys/klog.h>
#endif
#include <ewoksys/proc.h>

/* ramfb has no page-release interrupt. Pace reuse at most once per
 * nominal 60 Hz refresh. This is not a host vblank acknowledgement. */
#define PERIOD_NS 16666667ull
#define RETIRE_FLOOR_NS 16000000ull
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
static uint64_t published, deadline, copy_budget;
static virt_fb_rect_t stale[VIRT_FB_DAMAGE_MAX];
static uint32_t stale_count;
static uint8_t valid[2];
static const void* last_src;

static uint64_t now_ns(void) {
    uint64_t ns;
    kernel_tic_nsec(&ns);
    return ns;
}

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
    published = now_ns();
    /* Preserve the target phase across short overruns. Restart after
       an idle gap instead of issuing consecutive catch-up frames. */
    deadline += PERIOD_NS;
    if(deadline <= published || deadline > published + PERIOD_NS)
        deadline = published + PERIOD_NS;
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
    stale_count = 0;
    valid[0] = valid[1] = 0;
    copy_budget = 0;
    deadline = now_ns();
    return present(front);
}

/* Scanline union. Sort at most eight horizontal spans once and
   never write overlapping pixels twice, even when damage repeats. */
static uint32_t copy_damage(uint32_t* dst, const uint32_t* src,
        const virt_fb_rect_t* rects, uint32_t count) {
    virt_fb_rect_t spans[2 * VIRT_FB_DAMAGE_MAX];
    uint32_t n = count + (pages[1] ? stale_count : 0);
    uint32_t top = _fb_info.height, bottom = 0;
    for(uint32_t i = 0; i < n; i++) {
        virt_fb_rect_t r = i < count ? rects[i] : stale[i-count];
        uint32_t j = i;
        while(j && spans[j-1].x > r.x) {
            spans[j] = spans[j-1];
            j--;
        }
        spans[j] = r;
        if(top > r.y) top = r.y;
        if(bottom < r.y+r.h) bottom = r.y+r.h;
    }
    uint32_t bytes = 0;
    for(uint32_t y = top; y < bottom; y++) {
        uint32_t right = 0;
        for(uint32_t i = 0; i < n; i++) {
            virt_fb_rect_t r = spans[i];
            if(y < r.y || y >= r.y+r.h || r.x+r.w <= right) continue;
            uint32_t left = r.x > right ? r.x : right;
            uint32_t pos = y * _fb_info.width + left;
            right = r.x+r.w;
            memcpy(dst + pos, src + pos, (right-left) * 4);
            bytes += (right-left) * 4;
        }
    }
    return bytes;
}

uint32_t virt_fb_publish(const void* src, uint32_t size) {
    return virt_fb_publish_damage(src, size, NULL, 0);
}

uint32_t virt_fb_publish_damage(const void* src, uint32_t size,
        const virt_fb_rect_t* rects, uint32_t count) {
    if(!src || !size || size != _fb_info.size || count > VIRT_FB_DAMAGE_MAX ||
            (count && !rects)) return 0;
    for(uint32_t i = 0; i < count; i++) {
        virt_fb_rect_t r = rects[i];
        if(!r.w || !r.h || r.x >= _fb_info.width || r.y >= _fb_info.height ||
                r.w > _fb_info.width-r.x || r.h > _fb_info.height-r.y)
            return 0;
    }
    unsigned back = pages[1] ? front ^ 1 : front;
    uint64_t begin = 0;
    if(pages[1]) {
        /* Schedule publication, not the start of the copy. Never write a
           retired page earlier than the original 16 ms reuse floor. */
        uint64_t start = deadline - copy_budget;
        if(start < published + RETIRE_FLOOR_NS)
            start = published + RETIRE_FLOOR_NS;
        begin = now_ns();
        if(begin < start) {
            uint64_t wait = start - begin;
            if(proc_nsleep_precise(wait) < 0)
                usleep((wait + 999)/1000);
            begin = now_ns();
        }
    }
    uint32_t* dst = (uint32_t*)pages[back];
    /* The alternating back page is two frames old. Repair both damage
       sets from the current complete canvas, never from live scanout.
       An unknown page, new canvas or failed flip forces a full copy. */
    if(src != last_src) {
        valid[0] = valid[1] = 0;
        last_src = src;
    }
    if(count && valid[back] && (!pages[1] || stale_count)) {
        size = copy_damage(dst, src, rects, count);
    } else {
        memcpy(dst, src, size);
    }
    if(pages[1] && present(back) < 0) {
        valid[0] = valid[1] = 0;
        stale_count = 0;
        return 0;
    }
    if(pages[1]) {
        uint64_t elapsed = published - begin;
        if(elapsed > PERIOD_NS - RETIRE_FLOOR_NS)
            elapsed = PERIOD_NS - RETIRE_FLOOR_NS;
        copy_budget = (copy_budget * 3 + elapsed) / 4;
    }
    valid[back] = 1;
    if(count) memcpy(stale, rects, count * sizeof(*stale));
    stale_count = count;
#ifdef VIRT_RAMFB_TRACE
    /* Host diagnostic only. The first 32-bit word is the committed
       sequence, followed by 256 (sequence, guest us, RAM GPA) records.
       The guest clock wraps after ~71 minutes. */
    static volatile uint32_t *mb;
    uint64_t now;
    kernel_tic_nsec(&now);
    if (!mb) {
        mb = (volatile uint32_t*)dma_alloc(4096);
        if (!mb) return size;
        mb[0] = 0;
        klog("NSH_MAILBOX %x\n", (uint32_t)dma_phy_addr((ewokos_addr_t)mb));
    }
    uint32_t seq = mb[0] + 1;
    uint32_t i = 1 + ((seq - 1) % 256) * 3;
    mb[i] = seq;
    mb[i+1] = now/1000;
    mb[i+2] = dma_phy_addr(pages[front]);
    __sync_synchronize();
    mb[0] = seq;
#endif
    return size;
}

disp_info_t* virt_get_fbinfo(void) {
    return &_fb_info;
}
