#include <stdint.h>
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { W = 97, H = 56, BYTES = W * H * 4 };
static uint32_t screen[2][W*H], src[2][W*H];
static uint64_t clock_ns;
static unsigned allocs, max_pages = 2, fail;
static int fw_init(void) { return 0; }
static uintptr_t dma_alloc(uint32_t n) {
    assert(n >= BYTES && allocs < 2);
    return allocs < max_pages ? (uintptr_t)screen[allocs++] : 0;
}
#define mmio_map_offset(a,b) 1
#define dma_phy_addr(p) (p)
#define kernel_tic_nsec(p) (*(p) = clock_ns)
static int proc_nsleep_precise(uint64_t ns) {
    clock_ns += ns;
    return 0;
}
#define usleep(us) (clock_ns += (us)*1000)
#include "../src/framebuffer.c"

int fw_set_cfg(const char* path, void* cfg, int len) {
    assert(!strcmp(path,"etc/ramfb") && len == (int)sizeof(struct fb_cfg));
    struct fb_cfg* c = cfg;
    assert(BE32(c->stride) == W * 4);
    clock_ns += 450000; /* simulated transfer duration */
    if(fail) return -1;
    return 0;
}

int main(int argc, char **argv) {
    (void)argv;
    max_pages = argc > 1 ? 1 : 2;
    memset(src[0], 1, BYTES);
    memset(src[1], 2, BYTES);
    assert(virt_fb_init(W, H, 32) == 0);
    if(max_pages == 2) {
        /* Simulated work must fit inside each slot, including roundoff. */
        uint64_t start = deadline;
        for(int i = 0; i < 120; i++) {
            assert(virt_fb_publish(src[0], BYTES) == BYTES);
            if(i == 30) clock_ns += PERIOD_NS + 1000000;
        }
        assert(published >= start + 119 * PERIOD_NS);
        assert(published < start + 119 * PERIOD_NS + 1000);
    }
    virt_fb_rect_t bad = { UINT32_MAX, 0, 2, 1 };
    assert(virt_fb_publish_damage(src[0], BYTES, &bad, 1) == 0);
    srand(1);
    for(unsigned frame = 1; frame <= 10000; frame++) {
        uint32_t* buf = src[(frame/19)&1];
        if(frame%79 == 0) {
            fail = 0;
            memset(buf, 3, BYTES);
            assert(virt_fb_init(W,H,32) == 0);
        }
        virt_fb_rect_t r[4];
        unsigned n = 1 + rand()%4;
        for(unsigned i = 0; i < n; i++) {
            unsigned x = rand()%W, y = rand()%H;
            r[i] = (virt_fb_rect_t){ x,y, 1 + rand()%(W-x), 1 + rand()%(H-y) };
            for(unsigned j = y; j < y+r[i].h; j++)
                for(unsigned k = x; k < x+r[i].w; k++)
                    buf[j*W+k] = frame;
        }
        unsigned old = front;
        uint64_t before = published;
        fail = max_pages == 2 && frame%71 == 0;
        unsigned bytes = frame%43 ? virt_fb_publish_damage(buf,BYTES,r,n) :
                                    virt_fb_publish(buf,BYTES);
        if(max_pages == 2) assert(clock_ns-before >= RETIRE_FLOOR_NS);
        if(fail) {
            assert(!bytes && old == front);
            continue;
        }
        assert(bytes && bytes <= BYTES);
        assert((old != front) == (max_pages == 2));
        assert(!memcmp(screen[front],buf,BYTES));
    }
    printf("RAMFB_OK pages=%u frames=10000\n", max_pages);
}
