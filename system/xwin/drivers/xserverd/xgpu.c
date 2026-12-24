#include "xgpu.h"
#include <g2dclient/g2dclient.h>
#include <graph/graph_g2d.h>
#include <graph/graph_ex.h>
#include <ewoksys/mstr.h>
#include <stdio.h>
#include <string.h>

/* All calls (including the diagnostic read) run under the X server lock.
 * A successful device request can include an alignment tail in g2dd.
 * Only the driver knows which commands actually reached the hardware. */
static struct { unsigned device, local; } routes[X_PATHS];

static uint32_t backend;
static bool small_blits;

void x_gpu_small(bool enabled) {
    small_blits = enabled && backend == 690;
    graph_g2d_small_blits(small_blits);
}

void x_gpu_init(void) {
    if(g2d_get_version(&backend) != 0) backend = 0;
    x_gpu_small(true);
}

static void record(x_path_t path, int result) {
    if(result > 0) routes[path].device++;
    else if(result == 0) routes[path].local++;
}

static unsigned opaque_hits;
static uint64_t opaque_pixels;

void x_gpu_opaque_hit(int w, int h) {
    ++opaque_hits;
    opaque_pixels += (uint64_t)w*h;
}

char* x_route_stats(void) {
    static const char* const name[X_PATHS] = {
        "compose", "alpha", "backdrop", "glass", "glass-blur", "overview-blur",
        "zoom", "minimize", "save", "slide", "overview", "preview"
    };
    str_t* out = str_new("xserverd requests (device may include driver CPU fallback)\n");
    char mode[96];
    snprintf(mode, sizeof mode, "backend=%u blits=%s min_pixels=%u glass_radius=%u\n",
            backend, small_blits ? "small" : "normal", small_blits ? 1u : G2D_MIN_SIZE,
            backend == 690 ? 16u : 20u);
    str_add(out, mode);
    for(int i=0; i<X_PATHS; i++) {
        char line[80];
        snprintf(line,sizeof line,"%s device=%u local=%u\n",name[i],routes[i].device,routes[i].local);
        str_add(out,line);
    }
    /* The two composition blits count once per workspace update. */
    unsigned millions = opaque_pixels/1000000;
    unsigned tail = opaque_pixels%1000000;
    if(millions)
        snprintf(mode,sizeof mode,"opaque_damage hits=%u pixels=%u%06u\n",opaque_hits,millions,tail);
    else
        snprintf(mode,sizeof mode,"opaque_damage hits=%u pixels=%u\n",opaque_hits,tail);
    str_add(out,mode);
    return str_detach(out);
}

graph_t* x_scratch(int w, int h) {
    if(w <= 0 || h <= 0 || (int64_t)w*h > 0x1fffffff) return NULL;
    graph_t* g = graph_new_shm(w,h);
    if(!g) g = graph_new(NULL,w,h);
    if(g && !g->buffer) {
        graph_free(g);
        return NULL;
    }
    return g;
}

void x_blit(x_path_t path, graph_t* src, int sx, int sy, int sw, int sh,
        graph_t* dst, int dx, int dy, int dw, int dh) {
    record(path,graph_blt_routed(src,sx,sy,sw,sh,dst,dx,dy,dw,dh));
}

void x_alpha(x_path_t path, graph_t* src, int sx, int sy, int sw, int sh,
        graph_t* dst, int dx, int dy, int dw, int dh, uint8_t alpha) {
    record(path,graph_blt_alpha_routed(src,sx,sy,sw,sh,dst,dx,dy,dw,dh,alpha));
}

graph_t* x_snapshot(x_path_t path, graph_t* src) {
    if(!src || !src->buffer) return NULL;
    graph_t* dst = x_scratch(src->w,src->h);
    if(dst) x_blit(path,src,0,0,src->w,src->h,dst,0,0,src->w,src->h);
    return dst;
}

/* Motion and live previews use the same nearest, source-over operation.
 * The ordinary arch alpha fallback is 1:1 only. Keep the original sampling
 * origin for offscreen windows; cropping the source first shifts the image. */
void x_stretch(x_path_t path, graph_t* src, graph_t* dst, grect_t r) {
    if(!src || !dst || !src->buffer || !dst->buffer || src->w<=0 || src->h<=0 ||
            r.w<=0 || r.h<=0) return;
    grect_t visible = r;
    grect_t bounds = {0,0,dst->w,dst->h};
    if(!grect_insect(&bounds,&visible)) return;
    if(visible.w == r.w && visible.h == r.h && graph_g2d_avaliable(src)==0 &&
            graph_g2d_avaliable(dst)==0 &&
            graph_blt_alpha_g2d(src,0,0,src->w,src->h,dst,r.x,r.y,r.w,r.h,255)==0) {
        record(path,1);
        return;
    }
    record(path,0);
    for(int y=visible.y; y<visible.y+visible.h; y++) {
        int sy = (int64_t)(y-r.y)*src->h/r.h;
        const uint32_t* row = src->buffer + sy*src->w;
        uint32_t* out = dst->buffer + y*dst->w;
        for(int x=visible.x; x<visible.x+visible.w; x++) {
            uint32_t c = row[(int64_t)(x-r.x)*src->w/r.w];
            unsigned a = c >> 24;
            if(a == 255) out[x] = c;
            else if(a > 1)
                graph_pixel_argb_raw(dst,x,y,(a*255)>>8,c>>16,c>>8,c);
        }
    }
}

/* A2D performs its own bilinear mip cascade. Keep the display and window
 * geometry untouched; only allocate a padded target for non-64-byte rows.
 * The blur writes its target only at the last mip. A declined job can be
 * retried locally; graph_g2d quiesces on terminal faults before returning. */
static bool device_frost(graph_t* src, graph_t* dst, int radius) {
    int w=dst->w, h=dst->h;
    if(src->w!=w || src->h!=h || w<2 || h<2 || w>16384 || h>16384 ||
            graph_g2d_avaliable(src)!=0 || graph_g2d_avaliable(dst)!=0)
        return false;
    /* One bounded, compositor-private staging surface. Never change the
       physical pitch advertised to g2dd to match a different logical size. */
    static graph_t* pad;
    graph_t* target = dst;
    if(w&15) {
        int pitch=(w+15)&~15;
        if(pad && (pad->w!=pitch || pad->h!=h)) {
            graph_free(pad);
            pad=NULL;
        }
        target=pad ? pad : graph_new_shm(pitch,h);
        if((uint64_t)pitch*h <= 1024*1024) pad=target;
    }
    if(!target) return false;
    bool ok = (src==target || graph_blt_g2d(src,0,0,w,h,target,0,0,w,h)==0)
            && graph_gaussian_blur_g2d(target,0,0,w,h,radius)==0;
    if(target!=dst) {
        if(ok) x_blit(X_BACKDROP,target,0,0,w,h,dst,0,0,w,h);
        if(target!=pad) graph_free(target);
    }
    return ok;
}

bool x_frost(x_path_t path, graph_t* src, graph_t* dst, int w, int h, int radius) {
    if(w<2 || h<2 || !src || !dst || !src->buffer || !dst->buffer) return false;
    /* 690 rounds a radius of 20 up to a five-level mip cascade. Four
       levels keep the glass transition close to the software reference. */
    int device_radius = radius * (path == X_GLASS_BLUR ? 4 : 8);
    if(path == X_GLASS_BLUR && backend == 690) device_radius = 16;
    if(device_frost(src,dst,device_radius)) {
        record(path,1);
        return true;
    }
    /* A declined GPU job keeps the original low-resolution software path.
     * Use cached pixels here instead of walking an uncached DMA allocation. */
    graph_t* low = graph_new(NULL,w,h);
    if(!low || !low->buffer) {
        graph_free(low);
        return false;
    }
    if(path==X_GLASS_BLUR) graph_scale_tof_smooth(src,low,0.25f);
    else graph_scale_fit_tof_cpu(src,low);
    graph_gaussian_blur(low,0,0,w,h,radius);
    graph_scale_fit_tof_cpu(low,dst);
    graph_free(low);
    record(path,0);
    return true;
}
