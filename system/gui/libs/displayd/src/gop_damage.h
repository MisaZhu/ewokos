/* Optional rotated GOP path. Sole owner is the single-threaded display device.
 * Frame completion means a completed framebuffer write, not a panel VSYNC. */
#include <ewoksys/kernel_tic.h>

static int gop_enabled, gop_dirty, gop_ready;
static struct {
    uint64_t start, first, last, busy, peak, bytes;
    uint64_t frames, full, partial, fallback, errors, empty;
} fps;

static uint64_t display_us(void) {
    uint64_t ns = 0;
    kernel_tic_nsec(&ns);
    return ns / 1000u;
}

void fbdisplayd_enable_gop_damage(void) {
    gop_enabled = 1;
    gop_dirty = 1;
    fps.start = display_us();
}

static void frame_done(uint64_t begin, int32_t bytes, int partial, int fallback) {
    if(bytes <= 0) {
        if(bytes < 0) fps.errors++;
        else fps.empty++;
        return;
    }
    uint64_t end = display_us();
    uint64_t us = end >= begin ? end - begin : 0;
    if(!fps.frames) fps.first = end;
    fps.last = end;
    fps.busy += us;
    if(us > fps.peak) fps.peak = us;
    fps.bytes += (uint32_t)bytes;
    fps.frames++;
    if(partial) fps.partial++;
    else { fps.full++; gop_ready = 1; }
    if(fallback) fps.fallback++;
}

static char* display_fps_cmd(int argc, char** argv) {
    char* msg = malloc(640);
    if(!msg) return NULL;
    if(argc != 1) {
        if(argc != 2 || !argv[1] ||
                (strcmp(argv[1], "reset") && strcmp(argv[1], "full") && strcmp(argv[1], "dirty"))) {
            strcpy(msg, "usage: fps [reset|full|dirty]");
            return msg;
        }
        if(!strcmp(argv[1], "full")) gop_dirty = 0;
        if(!strcmp(argv[1], "dirty")) gop_dirty = 1;
        memset(&fps, 0, sizeof(fps));
        fps.start = display_us();
    }
    uint64_t now = display_us();
    uint64_t span = fps.last > fps.first ? fps.last - fps.first : 0;
    uint64_t rate = span && fps.frames > 1 ? (fps.frames - 1) * 100000000ULL / span : 0;
    snprintf(msg, 640,
        "frames=%llu full=%llu partial=%llu fallback=%llu elapsed_us=%llu busy_us=%llu bytes=%llu "
        "first_us=%llu last_us=%llu errors=%llu empty=%llu mode=%s rotate=%d depth=%u pitch=%u "
        "max_us=%llu fps_x100=%llu width=%u height=%u",
        (unsigned long long)fps.frames, (unsigned long long)fps.full,
        (unsigned long long)fps.partial, (unsigned long long)fps.fallback,
        (unsigned long long)(now >= fps.start ? now - fps.start : 0),
        (unsigned long long)fps.busy, (unsigned long long)fps.bytes,
        (unsigned long long)fps.first, (unsigned long long)fps.last,
        (unsigned long long)fps.errors, (unsigned long long)fps.empty,
        gop_dirty ? "dirty" : "full", _rotate, _fbinfo.depth, _fbinfo.pitch,
        (unsigned long long)fps.peak, (unsigned long long)rate, _fbinfo.width, _fbinfo.height);
    return msg;
}

/* Convert logical damage into ONE coherent scan-out update. Use half-open
 * endpoints, wide arithmetic for clipped client input and an aligned pitch.
 * One full update also covers sparse damage with a very large bounding box. */
static int gop_region(const grect_t* rects, uint32_t count, int sw, int sh, grect_t* out) {
    if(sw <= 0 || sh <= 0 || sw > 16384 || sh > 16384 || ((sw | sh) & 15)) return -1;
    int x0 = sw, y0 = sh, x1 = 0, y1 = 0;
    for(uint32_t i = 0; i < count; ++i) {
        int x = rects[i].x, y = rects[i].y;
        int64_t right = (int64_t)x + rects[i].w;
        int64_t bottom = (int64_t)y + rects[i].h;
        if(rects[i].w <= 0 || rects[i].h <= 0 || right <= 0 || bottom <= 0 || x >= sw || y >= sh)
            continue;
        if(x < x0) x0 = x > 0 ? x : 0;
        if(y < y0) y0 = y > 0 ? y : 0;
        if(right > x1) x1 = right < sw ? (int)right : sw;
        if(bottom > y1) y1 = bottom < sh ? (int)bottom : sh;
    }
    if(x1 <= x0 || y1 <= y0) return 0;
    align_span16(&x0, &x1, sw);
    align_span16(&y0, &y1, sh);
    *out = (grect_t){ x0, y0, x1 - x0, y1 - y0 };
    return (int64_t)out->w * out->h * 2 >= (int64_t)sw * sh ? -1 : 1;
}

/* -1: decline to the original full path, -2: terminal GPU failure.
 * Reuse the full-frame rotation allocation but leave its dimensions intact.
 * Pass the actual allocation size even for a narrow view: a g2dd cache
 * entry pins the first declared capacity until the mapping is evicted. */
static int gop_rotated_damage(const disp_shm_t* shm, const grect_t* rects, uint32_t n) {
    int sw = _zheight, sh = _zwidth;
    grect_t r;
    int eligible = gop_region(rects, n, sw, sh, &r);
    if(eligible <= 0) return eligible;
    if(!gop_ready || !g2d_rect_capable() || _rotate_g == NULL ||
            _rotate_g->w != sh || _rotate_g->h != sw || _rotate_g->shm_id <= 0 ||
            _fbinfo.width != (uint32_t)sh || _fbinfo.height != (uint32_t)sw ||
            _fbinfo.xoffset || _fbinfo.yoffset || _fbinfo.pitch < (uint32_t)sh * 4 ||
            (_fbinfo.pitch & 63) || (uint64_t)_fbinfo.pitch * sw > _fbinfo.size ||
            shm->size < (uint64_t)sw * sh * 4 || shm->shm_id <= 0)
        return -1;
    uint32_t pixels = (uint32_t)r.w * r.h;
    if(!_rect_g || (uint32_t)_rect_g->w * _rect_g->h < pixels) {
        /* Geometric growth avoids an allocation at every animation step. */
        uint32_t capacity = 16384;
        while(capacity < pixels) capacity *= 2;
        graph_t* fresh = graph_new_shm(128, capacity / 128);
        if(!fresh) return -1;
        graph_free(_rect_g);
        _rect_g = fresh;
    }

    g2d_canvas_t src = g2d_canvas(shm->shm_id, shm->size, sw, sh);
    g2d_canvas_t crop = g2d_canvas(_rect_g->shm_id, (uint32_t)_rect_g->w * _rect_g->h * 4, r.w, r.h);
    g2d_canvas_t rot = g2d_canvas(_rotate_g->shm_id, (uint32_t)sw * sh * 4, r.h, r.w);
    g2d_blit_req_t copy;
    g2d_blit_req_init(&copy, crop, src, g2d_rect(r.x, r.y, r.w, r.h), g2d_rect(0, 0, r.w, r.h), 255);
    int rc = g2d_blit(&copy);
    if(!rc) {
        g2d_rotate_req_t turn;
        g2d_rotate_req_init(&turn, crop, rot, G2D_ROTATE_90);
        rc = g2d_rotate(&turn);
    }
    if(!rc) {
        /* Clockwise: (x,y) -> (sh-1-y,x). The entire crop has rotated
         * before this single physical blit. No CPU patch writes to GOP. */
        g2d_blit_to_phy_req_t push;
        g2d_blit_to_phy_req_init(&push, rot, g2d_rect(0, 0, r.h, r.w),
                _fbinfo.phy_base, _fbinfo.size, sh, sw, _fbinfo.pitch,
                g2d_rect(sh - r.y - r.h, r.x, r.h, r.w));
        rc = g2d_blit_to_phy(&push);
    }
    if(!rc) return (int)(pixels * 4);
    if(rc == G2D_ERR_FAILED || rc == G2D_ERR_NOT_SUPPORTED) return -1;
    gop_ready = 0;
    g2d_quiesce_on_fault(rc);
    return -2;
}
