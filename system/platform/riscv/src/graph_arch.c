#include <graph/graph_arch.h>
#include <g2d_arch.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* riscv has no SIMD baseline: every hook here is plain scalar C. like the
   x86/aarch64 back ends this file is a thin delegation layer - each
   graph_*_arch clips exactly like its *_cpu reference and then hands a
   clean, fully in-bounds region to the matching scalar arch_g2d_* engine
   in g2d_arch.c (the alpha-mask blit is an inline scalar kernel). the
   engines ignore phy (riscv QEMU virt works on the virtual buffer), so 0
   is passed for it. note: system/platform/riscv/make.rule does not define
   ARCH_BOOST, so libgraph currently dispatches straight to the *_cpu
   references; these implementations complete the platform interface and
   become the active path if ARCH_BOOST is ever enabled (e.g. for an RVV
   engine), with identical clip and blend semantics. */

int graph_fill_arch(graph_t* g, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if(g == NULL || g->buffer == NULL || w <= 0 || h <= 0)
        return -1;
    grect_t r = {x, y, w, h};
    if(!graph_insect(g, &r))
        return 0;
    if(g->clip.w > 0 && g->clip.h > 0)
        grect_insect(&g->clip, &r);
    if(r.w <= 0 || r.h <= 0)
        return 0;

    /* opaque fill: row stores; translucent: scalar alpha fill with the
       same blend math as blt */
    if(color_a(color) == 0xff)
        arch_g2d_fill(g->buffer, 0, g->w, g->h, r.x, r.y, r.w, r.h, color);
    else
        arch_g2d_fill_alpha(g->buffer, g->w, g->h, r.x, r.y, r.w, r.h, color);
    return 0;
}

int graph_fill_triangle_arch(graph_t* g, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
        int32_t x3, int32_t y3, uint32_t color) {
    int32_t cx = 0, cy = 0, cw = 0, ch = 0;

    if(g == NULL || g->buffer == NULL)
        return -1;
    if(color_a(color) == 0)
        return 0;

    /* forward the active clip so the rasterizer cuts each span to it
       (clip_w/clip_h == 0 means the whole canvas) */
    if(g->clip.w > 0 && g->clip.h > 0) {
        cx = g->clip.x; cy = g->clip.y; cw = g->clip.w; ch = g->clip.h;
    }

    arch_g2d_fill_triangle(g->buffer, 0, g->w, g->h,
            x1, y1, x2, y2, x3, y3, cx, cy, cw, ch, color);
    return 0;
}

/* the outline is an anti-aliased edge walk with no accelerated line
   engine here: decline (-1) so the dispatcher draws it on the cpu. */
int graph_triangle_arch(graph_t* g, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
        int32_t x3, int32_t y3, uint32_t color) {
    (void)g; (void)x1; (void)y1; (void)x2; (void)y2; (void)x3; (void)y3; (void)color;
    return -1;
}

int graph_blt_arch(graph_t* src, int32_t sx, int32_t sy, int32_t sw, int32_t sh,
        graph_t* dst, int32_t dx, int32_t dy, int32_t dw, int32_t dh) {
    if(src == NULL || dst == NULL || src->buffer == NULL || dst->buffer == NULL)
        return -1;
    if(sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
        return -1;

    grect_t sr = {sx, sy, sw, sh};
    grect_t dr = {dx, dy, dw, dh};
    graph_insect(dst, &dr);
    if(dst->clip.w > 0 && dst->clip.h > 0)
        grect_insect(&dst->clip, &dr);
    /* what the dst bounds and clip cut off the left/top edge comes off the
       source too, so clipping crops the picture instead of shifting it */
    sr.x += dr.x - dx;
    sr.y += dr.y - dy;
    sr.w -= dr.x - dx;
    sr.h -= dr.y - dy;
    if(!graph_insect_with(src, &sr, dst, &dr))
        return 0;

    /* 1:1 copy of the clipped region (like the other arches, the
       destination size is sr.w/sr.h); the engine keeps overlapping copies
       within one buffer safe */
    arch_g2d_blt(src->buffer, 0, src->w, src->h, sr.x, sr.y, sr.w, sr.h,
            dst->buffer, 0, dst->w, dst->h, dr.x, dr.y, sr.w, sr.h);
    return 0;
}

int graph_blt_alpha_arch(graph_t* src, int32_t sx, int32_t sy, int32_t sw, int32_t sh,
        graph_t* dst, int32_t dx, int32_t dy, int32_t dw, int32_t dh, uint8_t alpha) {
    if(src == NULL || dst == NULL || src->buffer == NULL || dst->buffer == NULL)
        return -1;
    if(sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
        return -1;
    /* global alpha 0: nothing visible, skip entirely */
    if(alpha == 0)
        return 0;

    grect_t sr = {sx, sy, sw, sh};
    grect_t dr = {dx, dy, dw, dh};
    graph_insect(dst, &dr);
    if(dst->clip.w > 0 && dst->clip.h > 0)
        grect_insect(&dst->clip, &dr);
    /* what the dst bounds and clip cut off the left/top edge comes off the
       source too, so clipping crops the picture instead of shifting it */
    sr.x += dr.x - dx;
    sr.y += dr.y - dy;
    sr.w -= dr.x - dx;
    sr.h -= dr.y - dy;
    if(!graph_insect_with(src, &sr, dst, &dr))
        return 0;

    /* 1:1 blend of the clipped region; the engine applies the same
       transparent/opaque fast paths and /255 blend math as the cpu */
    arch_g2d_blt_alpha(src->buffer, 0, src->w, src->h, sr.x, sr.y, sr.w, sr.h,
            dst->buffer, 0, dst->w, dst->h, dr.x, dr.y, sr.w, sr.h, alpha);
    return 0;
}

/* per-pixel alpha-mask combine, bit-identical to graph_blt_mask_cpu's inner
   op: where src alpha == 0 the destination pixel is cleared to 0; otherwise
   the destination RGB is kept and its alpha becomes min(dst_a, src_a). */
static inline uint32_t riscv_mask_alpha_px(uint32_t s, uint32_t d) {
    uint8_t sa = (uint8_t)((s >> 24) & 0xff);
    uint8_t da = (uint8_t)((d >> 24) & 0xff);
    if(sa == 0)
        return 0;
    if(da > sa)
        return ((uint32_t)sa << 24) | (d & 0x00ffffff);
    return d;
}

int graph_blt_alpha_mask_arch(graph_t* src, int32_t sx, int32_t sy, int32_t sw, int32_t sh,
        graph_t* dst, int32_t dx, int32_t dy, int32_t dw, int32_t dh) {
    if(src == NULL || dst == NULL || src->buffer == NULL || dst->buffer == NULL)
        return -1;
    if(sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
        return -1;

    grect_t sr = {sx, sy, sw, sh};
    grect_t dr = {dx, dy, dw, dh};
    graph_insect(dst, &dr);
    if(dst->clip.w > 0 && dst->clip.h > 0)
        grect_insect(&dst->clip, &dr);
    /* what the dst bounds and clip cut off the left/top edge comes off the
       source too, so clipping crops the picture instead of shifting it */
    sr.x += dr.x - dx;
    sr.y += dr.y - dy;
    sr.w -= dr.x - dx;
    sr.h -= dr.y - dy;
    if(!graph_insect_with(src, &sr, dst, &dr))
        return 0;

    int32_t ex = sr.x + sr.w;
    int32_t ey = sr.y + sr.h;
    for(int32_t syi = sr.y, dyi = dr.y; syi < ey; ++syi, ++dyi) {
        const uint32_t* srow = src->buffer + (size_t)syi * src->w;
        uint32_t* drow = dst->buffer + (size_t)dyi * dst->w;
        for(int32_t sxi = sr.x, dxi = dr.x; sxi < ex; ++sxi, ++dxi)
            drow[dxi] = riscv_mask_alpha_px(srow[sxi], drow[dxi]);
    }
    return 0;
}

int graph_gaussian_blur_arch(graph_t* g, int x, int y, int w, int h, int r) {
    if(g == NULL || g->buffer == NULL)
        return -1;
    /* replicate graph_gaussian_blur_cpu's clip so the engine sees the exact
       same intersected rect (the engine reproduces its box semantics) */
    grect_t ir = {x, y, w, h};
    if(!graph_insect(g, &ir))
        return 0;
    arch_g2d_gaussian(g->buffer, 0, g->w, g->h, ir.x, ir.y, ir.w, ir.h, r);
    return 0;
}

int graph_scale_tof_arch(graph_t* g, graph_t* dst, double scale) {
    if(g == NULL || dst == NULL || g->buffer == NULL || dst->buffer == NULL)
        return -1;
    if(scale <= 0.0 || g->w <= 0 || g->h <= 0 || dst->w <= 0 || dst->h <= 0)
        return -1;
    /* derive the 16.16 source step from the scale factor exactly the way
       graph_scale_tof_cpu does ((uint32_t)(FIXED_SCALE/scale)), NOT from the
       src/dst dimension ratio, so the separable bilinear stays bit-exact */
    float fscale = (float)scale;
    uint32_t inv = (uint32_t)(65536.0f / fscale);
    arch_g2d_scale_inv(g->buffer, 0, g->w, g->h,
            dst->buffer, 0, dst->w, dst->h, inv, inv);
    return 0;
}

int graph_scale_tof_fast_arch(graph_t* g, graph_t* dst, double scale) {
    if(g == NULL || dst == NULL || g->buffer == NULL || dst->buffer == NULL)
        return -1;
    if(scale <= 0.0 || g->w <= 0 || g->h <= 0 || dst->w <= 0 || dst->h <= 0)
        return -1;
    float fscale = (float)scale;
    uint32_t inv = (uint32_t)(65536.0f / fscale);
    arch_g2d_scale_inv(g->buffer, 0, g->w, g->h,
            dst->buffer, 0, dst->w, dst->h, inv, inv);
    return 0;
}

int graph_rotate_to_arch(graph_t* g, graph_t* dst, int rot) {
    if(g == NULL || dst == NULL || g->buffer == NULL || dst->buffer == NULL ||
            g->w <= 0 || g->h <= 0)
        return -1;

    /* the g2d engine writes the rotated surface into dst; make sure dst is
       large enough for the quadrant (90/270 swap the dimensions) */
    if(rot == G_ROTATE_90 || rot == G_ROTATE_270) {
        if(dst->w < g->h || dst->h < g->w)
            return -1;
    }
    else if(rot == G_ROTATE_180) {
        if(dst->w < g->w || dst->h < g->h)
            return -1;
    }
    else
        return -1;

    /* quadrant rot codes map 1:1 to clockwise degrees */
    arch_g2d_rotate(g->buffer, 0, g->w, g->h,
            dst->buffer, 0, dst->w, dst->h, rot * 90);
    return 0;
}

/* ========================================================================
 * Pixel-format conversions (scalar implementations of the libgraph
 * *_arch hooks; the cpu references in uv12.c/rgb15.c/rgb24.c carry the
 * same math).
 *
 * argb_2_nv12 / argb_2_rgb15 walk the source 180-degrees rotated exactly like
 * the CPU backwards scan: output (y,x) reads in[(h-1-y)*w + (w-1-x)].
 * ====================================================================== */

static inline uint32_t conv_src_rot(const uint32_t* in, int w, int h, int y, int x) {
    return in[(h - 1 - y) * w + (w - 1 - x)];
}

static inline uint8_t conv_rgb_to_y(uint32_t px) {
    uint32_t b = px & 0xff, g = (px >> 8) & 0xff, r = (px >> 16) & 0xff;
    return (uint8_t)((306 * r + 601 * g + 117 * b) >> 10);
}

static inline void conv_rgb_to_uv(uint32_t px, uint8_t* uv) {
    int32_t b = (int32_t)(px & 0xff), g = (int32_t)((px >> 8) & 0xff), r = (int32_t)((px >> 16) & 0xff);
    uv[0] = (uint8_t)(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
    uv[1] = (uint8_t)(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
}

static inline uint16_t conv_rgb_to_555(uint32_t px) {
    uint32_t b = px & 0xff, g = (px >> 8) & 0xff, r = (px >> 16) & 0xff;
    return (uint16_t)(((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
}

static inline uint32_t conv_555_to_argb(uint32_t v) {
    uint32_t r = (v >> 10) & 0x1f, g = (v >> 5) & 0x1f, b = v & 0x1f;
    r = (r << 3) | (r >> 2); g = (g << 3) | (g >> 2); b = (b << 3) | (b >> 2);
    return 0xff000000u | (r << 16) | (g << 8) | b;
}

int argb_2_nv12_arch(uint8_t* out, uint32_t* in, int w, int h) {
    if(out == NULL || in == NULL || w <= 0 || h <= 0)
        return -1;

    uint8_t* y_plane = out;
    uint8_t* uv_plane = out + w * h;

    for(int y = 0; y < h; y += 2) {
        uint8_t* y_row0 = y_plane + y * w;
        uint8_t* y_row1 = (y + 1 < h) ? (y_row0 + w) : NULL;
        uint8_t* uv_row = uv_plane + (y >> 1) * w;
        int x = 0;

        if(y + 1 < h) {
            for(; x + 1 < w; x += 2) {
                uint32_t p00 = conv_src_rot(in, w, h, y, x);
                uint32_t p01 = conv_src_rot(in, w, h, y, x + 1);
                uint32_t p10 = conv_src_rot(in, w, h, y + 1, x);
                uint32_t p11 = conv_src_rot(in, w, h, y + 1, x + 1);
                y_row0[x]     = conv_rgb_to_y(p00);
                y_row0[x + 1] = conv_rgb_to_y(p01);
                y_row1[x]     = conv_rgb_to_y(p10);
                y_row1[x + 1] = conv_rgb_to_y(p11);
                conv_rgb_to_uv(p00, uv_row + x);
            }
            if(x < w) {
                y_row0[x] = conv_rgb_to_y(conv_src_rot(in, w, h, y, x));
                y_row1[x] = conv_rgb_to_y(conv_src_rot(in, w, h, y + 1, x));
            }
        }
        else {
            for(; x < w; ++x)
                y_row0[x] = conv_rgb_to_y(conv_src_rot(in, w, h, y, x));
        }
    }
    return 0;
}

int argb_2_rgb15_arch(uint16_t* out, uint32_t* in, int w, int h) {
    if(out == NULL || in == NULL || w <= 0 || h <= 0)
        return -1;

    for(int y = 0; y < h; y++) {
        uint16_t* dst_row = out + y * w;
        for(int x = 0; x < w; ++x)
            dst_row[x] = conv_rgb_to_555(conv_src_rot(in, w, h, y, x));
    }
    return 0;
}

int rgb15_2_argb_arch(uint32_t* out, uint16_t* in, int w, int h) {
    if(out == NULL || in == NULL || w <= 0 || h <= 0)
        return -1;

    int n = w * h;
    for(int i = 0; i < n; ++i)
        out[i] = conv_555_to_argb(in[i]);
    return 0;
}

int rgb15be_2_argb_arch(uint32_t* out, const uint8_t* in, int bpr, int w, int h) {
    if(out == NULL || in == NULL || w <= 0 || h <= 0)
        return -1;

    for(int y = 0; y < h; y++) {
        const uint8_t* src_row = in + y * bpr;
        uint32_t* dst_row = out + y * w;
        for(int x = 0; x < w; ++x) {
            const uint8_t* p = src_row + x * 2;
            uint32_t v = ((uint32_t)p[0] << 8) | p[1];
            dst_row[x] = conv_555_to_argb(v);
        }
    }
    return 0;
}

int argb_2_rgb24_arch(uint32_t* out, uint32_t* in, int w, int h) {
    if(out == NULL || in == NULL || w <= 0 || h <= 0)
        return -1;

    int n = w * h;
    for(int i = 0; i < n; ++i)
        out[i] = in[i] & 0x00ffffffu;
    return 0;
}

int rgb24_2_argb_arch(uint32_t* out, uint32_t* in, int w, int h) {
    if(out == NULL || in == NULL || w <= 0 || h <= 0)
        return -1;

    int n = w * h;
    for(int i = 0; i < n; ++i)
        out[i] = 0xff000000u | (in[i] & 0x00ffffffu);
    return 0;
}

int rgb24be_2_argb_arch(uint32_t* out, const uint8_t* in, int bpr, int w, int h) {
    if(out == NULL || in == NULL || w <= 0 || h <= 0)
        return -1;

    for(int y = 0; y < h; y++) {
        const uint8_t* src_row = in + y * bpr;
        uint32_t* dst_row = out + y * w;
        for(int x = 0; x < w; ++x) {
            const uint8_t* p = src_row + x * 4;
            dst_row[x] = 0xff000000u | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
        }
    }
    return 0;
}

#ifdef __cplusplus
}
#endif