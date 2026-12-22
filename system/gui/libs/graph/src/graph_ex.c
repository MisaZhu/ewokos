#include <graph/graph_ex.h>
#include <graph/graph_arch.h>
#include <stdlib.h>
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

uint32_t graph_get_dark_color(uint32_t base) {
        uint32_t a, r, g, b;
        a = (base >> 24) & 0xff;
        r = (base >> 16) & 0xff;
        g = (base >> 8) & 0xff;
        b = base & 0xff;
        return argb(a, (r*2)/3, (g*2)/3, (b*2)/3);
}

uint32_t graph_get_bright_color(uint32_t base) {
        uint32_t a, r, g, b;
        a = (base >> 24) & 0xff;
        r = (base >> 16) & 0xff;
        g = (base >> 8) & 0xff;
        b = base & 0xff;

        r = r<0xAA ? r:0xAA;
        g = g<0xAA ? g:0xAA;
        b = b<0xAA ? b:0xAA;

        return argb(a, (r*4)/3, (g*4)/3, (b*4)/3);
}

void graph_get_3d_color(uint32_t base, uint32_t *dark, uint32_t *bright) {
    if(dark != NULL)
        *dark = graph_get_dark_color(base);
    if(bright != NULL)
        *bright = graph_get_bright_color(base);
}

void graph_fill_3d(graph_t* g, int x, int y, int w, int h, uint32_t color, bool rev) {
        uint32_t dark, bright;
        if(rev)
                graph_get_3d_color(color, &bright, &dark);
        else
                graph_get_3d_color(color, &dark, &bright);

        graph_fill_rect(g, x+1, y+1, w-2, h-2, color);
        graph_box_3d(g, x, y, w, h, bright, dark);
}

void graph_box_3d(graph_t* g,
                int x, int y, int w, int h,
                uint32_t bright_color, uint32_t dark_color) {
        graph_line(g, x, y, x+w-1, y, bright_color);
        graph_line(g, x, y+1, x, y+h-1, bright_color);
        graph_line(g, x+w-1, y, x+w-1, y+h-1, dark_color);
        graph_line(g, x, y+h-1, x+w-1, y+h-1, dark_color);
}

void graph_frame(graph_t* g, int x, int y, int w, int h, int width, uint32_t base_color, bool rev) {
        uint32_t dark, bright;
        if(rev)
                graph_get_3d_color(base_color, &bright, &dark);
        else
                graph_get_3d_color(base_color, &dark, &bright);

        graph_box_3d(g, x, y, w, h, bright, dark);
        for(int i=1; i<(width-1); i++) {
                graph_rect(g, x+i, y+i, w-i*2, h-i*2, base_color);
        }
        graph_box_3d(g, x+width-1, y+width-1, w-width*2+2, h-width*2+2, dark, bright);
}

void graph_draw_dot_pattern(graph_t* g,int x, int y, int w, int h, uint32_t c1, uint32_t c2, uint8_t dspace, uint8_t dw) {
        int i = 0;
        int j = 0;
        bool shift = false;
        grect_t ir = {x, y, w, h};
    if(!graph_insect(g, &ir))
        return;

        x = ir.x;
        y = ir.y;
        w = ir.w;
        h = ir.h;

        graph_fill_rect(g, x, y, w, h, c1);
        while(j < h) {
                while(i < w) {
                        if(dw == 1)
                                graph_set_pixel(g, x+i, y+j, c2);
                        else
                                graph_fill_rect(g, x+i, y+j, dw, dw, c2);
                        i += dw + dspace;
                }
                i = shift ? 0:(dw + dspace)/2;
                shift = !shift;
                j += (dw + dspace);
        }
}

static inline uint32_t grad_color(uint32_t c1, uint32_t c2,
        int32_t i, int32_t total) {
        int32_t a1 = (c1 >> 24) & 0xff, a2 = (c2 >> 24) & 0xff;
        int32_t r1 = (c1 >> 16) & 0xff, r2 = (c2 >> 16) & 0xff;
        int32_t g1 = (c1 >> 8) & 0xff, g2 = (c2 >> 8) & 0xff;
        int32_t b1 = c1 & 0xff, b2 = c2 & 0xff;
        int32_t a = a1 + (((a2 - a1) * i) / total);
        int32_t r = r1 + (((r2 - r1) * i) / total);
        int32_t g = g1 + (((g2 - g1) * i) / total);
        int32_t b = b1 + (((b2 - b1) * i) / total);
        return (uint32_t)((a << 24) | (r << 16) | (g << 8) | b);
}

static void grad_fill_rows_cpu(graph_t* g, int32_t x, int32_t y, int32_t w,
        int32_t h, uint32_t c1, uint32_t c2, int32_t y0, int32_t h0) {
        for(int32_t yy = y; yy < y + h; yy++) {
                uint32_t c = grad_color(c1, c2, (yy - y0) + 1, h0);
                uint32_t* row = g->buffer + (int64_t)yy * g->w + x;
                for(int32_t xx = 0; xx < w; xx++)
                        row[xx] = c;
        }
}

void graph_gradation(graph_t* graph, int x, int y, int w, int h, uint32_t c1, uint32_t c2, bool vertical) {
        if(graph == NULL || graph->buffer == NULL || w <= 0 || h <= 0)
                return;
        int32_t x0 = x, y0 = y, w0 = w, h0 = h;
        grect_t r = {x, y, w, h};
        if(!graph_insect(graph, &r))
                return;
        if(graph->clip.w > 0 && graph->clip.h > 0) {
                if(!grect_insect(&graph->clip, &r))
                        return;
        }
        x = r.x; y = r.y; w = r.w; h = r.h;

        if(vertical) {
                /* Large GPU canvases are NOCACHE: a CPU pass over 4K is
                 * ~1.2s.  Emit the gradient as a few full-width GPU fills
                 * instead; 64 bands across 2160 rows is sub-1-level color
                 * steps and a few ms of DMA. */
                if(graph_g2d_avaliable(graph) == 0 &&
                        (int64_t)w0 * (int64_t)h0 >= 262144 &&
                        graph->clip.w == 0 && graph->clip.h == 0) {
                        const int32_t bands = 64;
                        for(int32_t b = 0; b < bands; b++) {
                                int32_t by0 = y0 + (int32_t)(((int64_t)h0 * b) / bands);
                                int32_t by1 = y0 + (int32_t)(((int64_t)h0 * (b + 1)) / bands);
                                if(by1 <= by0)
                                        continue;
                                int32_t mid = (by0 + by1) / 2;
                                uint32_t c = grad_color(c1, c2, (mid - y0) + 1, h0);
                                if(graph_fill_g2d(graph, x0, by0, w0, by1 - by0, c) != 0)
                                        grad_fill_rows_cpu(graph, x, by0, w, by1 - by0,
                                                c1, c2, y0, h0);
                        }
                        return;
                }
                grad_fill_rows_cpu(graph, x, y, w, h, c1, c2, y0, h0);
                return;
        }
        for(int32_t xx = x; xx < x + w; xx++) {
                uint32_t c = grad_color(c1, c2, (xx - x0) + 1, w0);
                for(int32_t yy = y; yy < y + h; yy++)
                        graph->buffer[(int64_t)yy * graph->w + xx] = c;
        }
}

void graph_gaussian_blur_cpu(graph_t* g, int x, int y, int w, int h, int r) {
    if (g == NULL || r <= 0) {
        return;
    }

    grect_t ir = {x, y, w, h};
    if(!graph_insect(g, &ir))
        return;
    
    x = ir.x;
    y = ir.y;
    w = ir.w;
    h = ir.h;
    
    // Allocate temporary buffer (only need one line size)
    uint32_t* line_buffer = (uint32_t*)malloc(w * sizeof(uint32_t));
    if (line_buffer == NULL) {
        return;
    }
    
    // Pre-calculate left and right boundary offsets to avoid repeated calculation
    int left_bound = r;
    int right_bound = w - r;
    
    // Horizontal blur and store result to line_buffer
    for (int iy = 0; iy < h; iy++) {
        int src_y = y + iy;
        
        // Process left boundary area
        for (int ix = 0; ix < left_bound; ix++) {
            int sumR = 0, sumG = 0, sumB = 0, count = 0;
            uint8_t alpha = 0xFF;
            
            for (int dx = -r; dx <= r; dx++) {
                int nx = ix + dx;
                if (nx >= 0 && nx < w) {
                    uint32_t pixel = graph_get_pixel(g, x + nx, src_y);
                    alpha = (pixel >> 24) & 0xff;
                    sumR += (pixel >> 16) & 0xff;
                    sumG += (pixel >> 8) & 0xff;
                    sumB += pixel & 0xff;
                    count++;
                }
            }
            
            uint8_t avgR = sumR / count;
            uint8_t avgG = sumG / count;
            uint8_t avgB = sumB / count;
            line_buffer[ix] = (alpha << 24) | (avgR << 16) | (avgG << 8) | avgB;
        }
        
        // Process middle area (using sliding window optimization)
        for (int ix = left_bound; ix < right_bound; ix++) {
            int sumR = 0, sumG = 0, sumB = 0;
            uint8_t alpha = 0xFF;
            
            // Initialize window
            for (int dx = -r; dx <= r; dx++) {
                uint32_t pixel = graph_get_pixel(g, x + ix + dx, src_y);
                alpha = (pixel >> 24) & 0xff;
                sumR += (pixel >> 16) & 0xff;
                sumG += (pixel >> 8) & 0xff;
                sumB += pixel & 0xff;
            }
            
            uint8_t avgR = sumR / (2 * r + 1);
            uint8_t avgG = sumG / (2 * r + 1);
            uint8_t avgB = sumB / (2 * r + 1);
            line_buffer[ix] = (alpha << 24) | (avgR << 16) | (avgG << 8) | avgB;
        }
        
        // Process right boundary area
        for (int ix = right_bound; ix < w; ix++) {
            int sumR = 0, sumG = 0, sumB = 0, count = 0;
            uint8_t alpha = 0xFF;
            
            for (int dx = -r; dx <= r; dx++) {
                int nx = ix + dx;
                if (nx >= 0 && nx < w) {
                    uint32_t pixel = graph_get_pixel(g, x + nx, src_y);
                    alpha = (pixel >> 24) & 0xff;
                    sumR += (pixel >> 16) & 0xff;
                    sumG += (pixel >> 8) & 0xff;
                    sumB += pixel & 0xff;
                    count++;
                }
            }
            
            uint8_t avgR = sumR / count;
            uint8_t avgG = sumG / count;
            uint8_t avgB = sumB / count;
            line_buffer[ix] = (alpha << 24) | (avgR << 16) | (avgG << 8) | avgB;
        }
        
        // Vertical blur and apply directly to original image
        for (int ix = 0; ix < w; ix++) {
            int sumR = 0, sumG = 0, sumB = 0, count = 0;
            uint8_t alpha = 0xFF;
            
            for (int dy = -r; dy <= r; dy++) {
                int ny = iy + dy;
                if (ny >= 0 && ny < h) {
                    uint32_t pixel;
                    if (dy == 0) {
                        // Current line is already in line_buffer
                        pixel = line_buffer[ix];
                    } else {
                        // Other lines need to be re-fetched
                        pixel = graph_get_pixel(g, x + ix, y + ny);
                    }
                    
                    alpha = (pixel >> 24) & 0xff;
                    sumR += (pixel >> 16) & 0xff;
                    sumG += (pixel >> 8) & 0xff;
                    sumB += pixel & 0xff;
                    count++;
                }
            }
            
            uint8_t avgR = sumR / count;
            uint8_t avgG = sumG / count;
            uint8_t avgB = sumB / count;
            graph_set_pixel(g, x + ix, y + iy, (alpha << 24) | (avgR << 16) | (avgG << 8) | avgB);
        }
    }
    
    // Free buffer
    free(line_buffer);
}

void graph_gaussian_blur(graph_t* g, int x, int y, int w, int h, int r) {
    if(r > w)
        r = w;
    if(r > h)
        r = h;

    if(graph_g2d_avaliable(g) == 0) {
        if(graph_gaussian_blur_g2d(g, x, y, w, h, r) == 0)
            return;
    }
#ifdef ARCH_BOOST
    if(graph_gaussian_blur_arch(g, x, y, w, h, r) == 0)
        return;
#endif
    graph_gaussian_blur_cpu(g, x, y, w, h, r);
}

/*drop shadow of a rounded rect: the silhouette of the box [x,y,w-shadow,h-shadow)
  moved by shadow/2 and gaussian blurred by the rest, kept only outside the box
  itself, so it fills the right/bottom bands of width shadow inside (x,y,w,h).*/
void graph_shadow_round(graph_t* g, int x, int y, int w, int h, int round, uint8_t shadow, uint32_t color) {
    if(g == NULL || g->buffer == NULL || shadow == 0)
        return;
    int fw = w - shadow;
    int fh = h - shadow;
    if(fw <= 0 || fh <= 0)
        return;
    if(round < 0) round = 0;
    if(round > fw/2) round = fw/2;
    if(round > fh/2) round = fh/2;

    /*off+blur == shadow so the falloff runs out exactly at the band edge*/
    int off = shadow/2;
    int blur = 2;
    int pad = shadow; /*>= blur: no read pixel ever has samples beyond the mask*/
    int mw = fw + shadow + 2*pad;
    int mh = fh + shadow + 2*pad;

    /*the mask is a pure function of (fw, fh, round, shadow) - color is
      applied later from the calibrated falloff - and it is read-only
      after the blur, so cache it per geometry.  a desktop renders
      several differently-sized shadowed windows per frame, so this is
      a small multi-slot set: a single slot thrashed every window
      switch and rebuilt (clear + rounded fill + blur dispatches + a
      full-size shm round trip) per render even though every geometry
      was stable across frames.*/
    #define SHADOW_MASK_SLOTS 8
    static graph_t* _mask_slot[SHADOW_MASK_SLOTS];
    static int _mask_fw[SHADOW_MASK_SLOTS], _mask_fh[SHADOW_MASK_SLOTS];
    static int _mask_round[SHADOW_MASK_SLOTS], _mask_shadow[SHADOW_MASK_SLOTS];
    static uint32_t _mask_evict;
    static uint8_t* _shadow_alpha[SHADOW_MASK_SLOTS];
    static uint8_t _shadow_strength[SHADOW_MASK_SLOTS];
    int selected = -1;
    graph_t* m = NULL;
    for(int i = 0; i < SHADOW_MASK_SLOTS; i++) {
        if(_mask_slot[i] != NULL && _mask_fw[i] == fw && _mask_fh[i] == fh &&
                _mask_round[i] == round && _mask_shadow[i] == shadow) {
            m = _mask_slot[i];
            selected = i;
            break;
        }
    }
    if(m == NULL) {
        int slot = _mask_evict++ % SHADOW_MASK_SLOTS;
        selected = slot;
        free(_shadow_alpha[slot]);
        _shadow_alpha[slot] = NULL;
        if(_mask_slot[slot] != NULL)
            graph_free(_mask_slot[slot]);
        _mask_slot[slot] = NULL;
        m = graph_new_shm(mw, mh);
        if(m == NULL)
            return;

        /*the silhouette lives in the RGB channels of an opaque mask: the
          NEON gaussian blurs alpha too but the CPU fallback does not,
          intensity works with both*/
        graph_clear(m, 0xff000000);
        graph_fill_round(m, pad+off, pad+off, fw, fh, round, 0xffffffff);

        /*blur only the L the shadow occupies: a right strip of full height
          and the bottom strip left of it. The split runs where the
          silhouette is uniform along the axis the blur samples across, so
          clipping the kernel at the split changes nothing; a box too small
          for that is blurred whole.*/
        int xs = pad + fw - round - 2*shadow;
        int ys = pad + fh - round - 2*shadow;
        if(xs >= pad + off + round + blur &&
                ys >= pad + off + round + blur) {
            graph_gaussian_blur(m, xs, 0, mw - xs, mh, blur);
            graph_gaussian_blur(m, 0, ys, xs, mh - ys, blur);
        }
        else {
            graph_gaussian_blur(m, 0, 0, mw, mh, blur);
        }
        _mask_slot[slot] = m;
        _mask_fw[slot] = fw;
        _mask_fh[slot] = fh;
        _mask_round[slot] = round;
        _mask_shadow[slot] = shadow;
    }

    int cached_x0 = fw - round;
    int cached_y0 = fh - round;
    if(_shadow_alpha[selected] != NULL && _shadow_strength[selected] == color_a(color)) {
        const uint8_t* levels = _shadow_alpha[selected];
        for(int py = 0; py < h; py++)
            for(int px = py < cached_y0 ? cached_x0 : 0; px < w; px++) {
                uint32_t alpha = *levels++;
                if(alpha != 0)
                    graph_pixel(g, x+px, y+py, (alpha << 24) | (color & 0x00ffffff));
            }
        return;
    }
    size_t level_count = (size_t)cached_y0 * (w-cached_x0) + (size_t)(h-cached_y0)*w;
    if(_shadow_alpha[selected] == NULL)
        _shadow_alpha[selected] = malloc(level_count);
    uint8_t* levels = _shadow_alpha[selected];
    _shadow_strength[selected] = color_a(color);

    /*calibrate on the straight right band at mid height: the innermost
      column gets the full shadow colour, the outermost fades to nothing, so
      the look does not depend on which blur kernel the platform ships*/
    int my = pad + fh/2;
    uint32_t hi = color_r(m->buffer[my*mw + pad + fw]);
    uint32_t lo = color_r(m->buffer[my*mw + pad + fw + shadow - 1]);
    if(hi <= lo) {
        hi = 0xff;
        lo = 0;
    }
    uint32_t span = hi - lo;
    uint32_t a = color_a(color);

    /*the falloff maps mask level -> alpha through a divide per pixel;
       a 256-entry table of that function replaces it - the mask levels
       and the span are constants for this call*/
    uint8_t alpha_lut[256];
    for(int v = 0; v < 256; v++) {
        uint32_t lvl = (uint32_t)v;
        if(lvl <= lo)
            alpha_lut[v] = 0;
        else {
            if(lvl > hi)
                lvl = hi;
            alpha_lut[v] = (uint8_t)(a * (lvl - lo) / span);
        }
    }

    /*doubled coordinates keep the pixel centers in integers for the inside
      test: a pixel inside the box's own rounded rect is never touched*/
    int fw2 = fw*2, fh2 = fh*2, r2 = round*2;
    int rr = r2*r2;
    int x0 = fw - round; if(x0 < 0) x0 = 0;
    int x1 = fw + shadow;
    int y0 = fh - round; if(y0 < 0) y0 = 0;
    int y1 = fh + shadow;

    for(int py = 0; py < y1; py++) {
        int PY = py*2 + 1;
        int dy = (PY > fh2 - r2) ? PY - (fh2 - r2) : ((PY < r2) ? r2 - PY : 0);
        /*right strip: the shadow columns plus the corner squares left of
          them; below y0 the row extends over the bottom strip as well*/
        int px = (py < y0) ? x0 : 0;
        for(; px < x1; px++) {
            uint8_t* level = levels;
            if(levels != NULL) { *levels++ = 0; }
            int PX = px*2 + 1;
            int dx = (PX > fw2 - r2) ? PX - (fw2 - r2) : ((PX < r2) ? r2 - PX : 0);
            int dd = dx*dx + dy*dy;
            if(round > 0 ? dd < rr : dd == 0)
                continue; //inside the box itself

            uint32_t alpha =
                alpha_lut[color_r(m->buffer[(py+pad)*mw + px + pad])];
            if(level != NULL)
                *level = alpha;
            if(alpha == 0)
                continue;
            graph_pixel(g, x + px, y + py, (alpha << 24) | (color & 0x00ffffff));
        }
    }
    /*m stays cached per geometry - freed on the next rebuild*/
}

void graph_shadow(graph_t* g, int x, int y, int w, int h, uint8_t shadow, uint32_t color) {
    graph_shadow_round(g, x, y, w, h, 0, shadow, color);
}

/*rounded-rect membership for the liquid-glass slab: the same integer SDF
  the xlauncher dock glass uses (corner circle centred R in from each edge)*/
static inline bool liquid_glass_inside(int x, int y, int w, int h, int R) {
    if(x < 0 || y < 0 || x >= w || y >= h)
        return false;
    int cx = w/2, cy = h/2;
    int dx = abs(x-cx) - (cx-R);
    int dy = abs(y-cy) - (cy-R);
    if(dx > 0 && dy > 0)
        return dx*dx + dy*dy <= R*R;
    return true;
}

/*liquid-glass slab, the xlauncher dock glass minus the animated glint: the
  backdrop behind (x,y,w,h) is sampled from bg, frosted and lens-refracted
  (centre magnified, edges compressed) into a translucent rounded slab with
  a specular rim. bg is typically the screen/desktop graph sampled at the
  same coordinates; NULL bg falls back to plain translucent glass.*/
void graph_liquid_glass(graph_t* g, int x, int y, int w, int h, int round, graph_t* bg) {
    if(g == NULL || g->buffer == NULL || w <= 0 || h <= 0)
        return;

    grect_t r = {x, y, w, h};
    if(!graph_insect(g, &r))
        return;
    if(g->clip.w > 0 && g->clip.h > 0) {
        if(!grect_insect(&g->clip, &r))
            return;
    }
    int R = round;
    if(R < 0) R = 0;
    if(R > r.w/2) R = r.w/2;
    if(R > r.h/2) R = r.h/2;

    bool glass = false;
    if(bg != NULL && bg->buffer != NULL) {
        /*shm canvases so the frost blur and the blts can ride the
          g2d/arch acceleration paths instead of generic C*/
        graph_t* back = graph_new_shm(r.w, r.h);
        graph_t* lens = graph_new_shm(r.w, r.h);
        if(back != NULL && lens != NULL) {
            graph_blt(bg, r.x, r.y, r.w, r.h, back, 0, 0, r.w, r.h);
            graph_gaussian_blur(back, 0, 0, r.w, r.h, 6);
            float cx = r.w*0.5f, cy = r.h*0.5f;
            const float k = 0.15f;
            for(int yy = 0; yy < r.h; yy++) {
                float ny = (yy-cy)/cy;
                for(int xx = 0; xx < r.w; xx++) {
                    float nx = (xx-cx)/cx;
                    float rd = sqrtf(nx*nx+ny*ny);
                    if(rd > 1.0f) rd = 1.0f;
                    float f = 1.0f - k*(1.0f-rd*rd);
                    int sx = (int)(cx + nx*f*cx);
                    int sy = (int)(cy + ny*f*cy);
                    if(sx < 0) sx = 0;
                    if(sx >= r.w) sx = r.w-1;
                    if(sy < 0) sy = 0;
                    if(sy >= r.h) sy = r.h-1;
                    uint32_t c = back->buffer[sy*back->w+sx];
                    uint32_t a = liquid_glass_inside(xx, yy, r.w, r.h, R) ? 0x70 : 0;
                    lens->buffer[yy*lens->w+xx] = (a<<24)|(c&0x00ffffff);
                }
            }
            graph_blt_alpha_mask(lens, 0, 0, r.w, r.h, g, r.x, r.y, r.w, r.h);
            glass = true;
        }
        if(back != NULL)
            graph_free(back);
        if(lens != NULL)
            graph_free(lens);
    }
    if(!glass) {
        /*no backdrop available: plain translucent glass*/
        graph_fill_round(g, r.x, r.y, r.w, r.h, R, 0x70cfe4ff);
    }

    /*subtle neutral tint + top specular sheen (inset by R)*/
    graph_fill_round(g, r.x, r.y, r.w, r.h, R, 0x14ffffff);
    int sheen = r.h/3 > 2 ? r.h/3 : 2;
    if(r.w > 2*R)
        graph_fill_rect(g, r.x+R, r.y+1, r.w-2*R, sheen, 0x1affffff);
    /*bright rim + inner refraction band*/
    graph_round(g, r.x, r.y, r.w, r.h, R, 1, 0x80ffffff);
    if(r.w > 2 && r.h > 2)
        graph_round(g, r.x+1, r.y+1, r.w-2, r.h-2, R>1?R-1:0, 1, 0x28ffffff);
}

// Helper function: draw anti-aliased pixel (using integer alpha)
static inline void draw_aa_pixel_int_ex(graph_t* g, int32_t x, int32_t y, uint32_t color, uint8_t alpha) {
    if (alpha <= 0) return;

    if (alpha >= 255) {
        graph_pixel(g, x, y, color);
    } else {
        uint8_t r = (color >> 16) & 0xFF;
        uint8_t gc = (color >> 8) & 0xFF;
        uint8_t b = color & 0xFF;
        graph_pixel_argb(g, x, y, alpha, r, gc, b);
    }
}

// Helper function: determine color based on 45-degree diagonal
// cx, cy: coordinates relative to corner center (0,0) to (r-1, r-1)
// r: corner radius
// upper_color: color for upper-left/above diagonal
// lower_color: color for lower-right/below diagonal
static inline uint32_t get_45deg_color(int cx, int cy, int r, uint32_t upper_color, uint32_t lower_color) {
    // 45-degree diagonal: cx - cy = 0 (i.e., cx = cy)
    // cx - cy <= 0 means above/left of diagonal
    // cx - cy > 0 means below/right of diagonal
    return (cx - cy <= 0) ? upper_color : lower_color;
}

// Helper function: linear blend of two colors (t: 0.0 -> c1, 1.0 -> c2), rgb only
static inline uint32_t blend_45deg_color(uint32_t c1, uint32_t c2, float t) {
    int32_t r1 = (c1 >> 16) & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = c1 & 0xFF;
    int32_t r2 = (c2 >> 16) & 0xFF, g2 = (c2 >> 8) & 0xFF, b2 = c2 & 0xFF;
    uint32_t r = (uint32_t)(r1 + (float)(r2 - r1) * t);
    uint32_t g = (uint32_t)(g1 + (float)(g2 - g1) * t);
    uint32_t b = (uint32_t)(b1 + (float)(b2 - b1) * t);
    return 0xFF000000 | (r << 16) | (g << 8) | b;
}

// Dense corner coverage: 16x16 subpixel samples of the radial distance from the
// corner circle center (256 alpha levels, quantisation below one 8-bit step).
// On the corner square this radial test is exactly the rounded-rect SDF the xwm
// corner mask / xlauncher inRound use (their origin-relative corner test reduces
// to distance-from-center), and the symmetric 16x16 offset grid coincides with
// the mask's subpixel grid, so ring and corner-cut AA fringes align. The old 4x4
// grid quantised edge alpha to 16 steps (visible stair-stepping).
// draw_round_corner_3d caches the raster per radius, so the dense grid costs
// nothing per frame.
static inline float round_disk_coverage_3d(float px, float py, float radius) {
    float radius_sq = radius * radius;
    int covered = 0;

    for (int sy = 0; sy < 16; sy++) {
        float y = py + ((float)sy + 0.5f) * 0.0625f;
        float y2 = y * y;
        for (int sx = 0; sx < 16; sx++) {
            float x = px + ((float)sx + 0.5f) * 0.0625f;
            if ((x * x + y2) <= radius_sq)
                covered++;
        }
    }

    return (float)covered / 256.0f;
}

// Helper function: draw 3D rounded corner (quarter-circle ring coverage with 45-degree split)
// corner_x, corner_y: starting coordinates of corner rectangle area
// cx, cy: offset of corner center relative to corner
// r: corner radius
// rw: border width
// upper_color: color for upper-left/above diagonal
// lower_color: color for lower-right/below diagonal
// swap_45deg: whether to swap 45-degree split judgment (for bottom-left corner)
static inline void draw_round_corner_3d(graph_t* g, int32_t corner_x, int32_t corner_y,
                                        int32_t cx, int32_t cy, int32_t r, int32_t rw,
                                        uint32_t upper_color, uint32_t lower_color,
                                        int mirror_x, int mirror_y, bool swap_45deg) {
    /*Cache raster source samples, not their blend against a destination:
      applying the same AA operation preserves the integer rounding exactly.*/
    typedef struct {
        int r, rw;
        uint32_t upper, lower;
        bool swap;
        uint32_t* pixels;
    } corner_cache_t;
    static corner_cache_t cache[8];
    static unsigned evict;
    corner_cache_t* slot = NULL;
    for(unsigned i = 0; i < 8; i++) {
        corner_cache_t* c = &cache[i];
        if(c->pixels != NULL && c->r == r && c->rw == rw &&
                c->upper == upper_color && c->lower == lower_color && c->swap == swap_45deg) {
            for(int dy = 0; dy < r; dy++)
                for(int dx = 0; dx < r; dx++) {
                    uint32_t p = c->pixels[dy*r+dx];
                    draw_aa_pixel_int_ex(g, corner_x+cx+(mirror_x ? -dx : dx),
                            corner_y+cy+(mirror_y ? -dy : dy), p | 0xff000000, p >> 24);
                }
            return;
        }
    }
    if(r > 0 && r <= 256) {
        slot = &cache[evict++ % 8];
        free(slot->pixels);
        slot->pixels = calloc((size_t)r*r, sizeof(uint32_t));
        slot->r = r; slot->rw = rw;
        slot->upper = upper_color; slot->lower = lower_color; slot->swap = swap_45deg;
    }
    uint8_t upper_alpha = (upper_color >> 24) & 0xFF;
    uint8_t lower_alpha = (lower_color >> 24) & 0xFF;

    /*push the outer edge half a pixel past the mask-cut radius r: the xwm cuts
      the corner with an alpha mask at r AFTER drawing the ring, so if the ring
      outer boundary also sat at r the arc would be attenuated twice (ring cov
      x mask cov) and the border would vanish at the corners. With the bulge the
      ring fully covers the mask silhouette and the mask shapes its outer edge;
      inner boundary = concentric rounded rect at r-rw (border width rw)*/
    float outer_radius = (float)r + 0.5f;
    float inner_radius = (float)(r - rw);
    if (inner_radius < 0.0f)
        inner_radius = 0.0f;

    // Calculate clip bounds (like graph_fill_cpu)
    int32_t clip_min_x = 0, clip_min_y = 0, clip_max_x = g->w - 1, clip_max_y = g->h - 1;
    if(g->clip.w > 0 && g->clip.h > 0) {
        clip_min_x = g->clip.x;
        clip_min_y = g->clip.y;
        clip_max_x = g->clip.x + g->clip.w - 1;
        clip_max_y = g->clip.y + g->clip.h - 1;
    }

    for (int32_t dy = 0; dy < r; dy++) {
        for (int32_t dx = 0; dx < r; dx++) {
            // Calculate pixel position
            int px = corner_x + cx + (mirror_x ? -dx : dx);
            int py = corner_y + cy + (mirror_y ? -dy : dy);

            // Check if within clip bounds (like graph_fill_cpu)
            bool clipped = px < clip_min_x || px > clip_max_x || py < clip_min_y || py > clip_max_y;
            if(clipped && (slot == NULL || slot->pixels == NULL)) continue;

            /*dense radial coverage on the mask-aligned subpixel grid; the +0.5
              outer bulge keeps the ring covering the mask-cut silhouette*/
            float outer_cov = round_disk_coverage_3d((float)dx, (float)dy, outer_radius);
            if (outer_cov <= 0.0f) continue;

            float inner_cov = 0.0f;
            if (inner_radius > 0.0f)
                inner_cov = round_disk_coverage_3d((float)dx, (float)dy, inner_radius);

            float cov = outer_cov - inner_cov;
            if (cov <= 0.0f) continue;

            // Determine color (blend across the 45-degree light/shadow boundary)
            uint32_t c_near = upper_color, c_far = lower_color;
            uint8_t a_near = upper_alpha, a_far = lower_alpha;
            if (swap_45deg) {
                c_near = lower_color; c_far = upper_color;
                a_near = lower_alpha; a_far = upper_alpha;
            }
            // signed distance to the diagonal (dx == dy) in pixels,
            // blended over a band of r pixels so pure colors are reached
            // right before the straight-edge junctions
            float d = (float)(dx - dy) * 0.7071f;
            float t = 0.5f + d / (float)r;
            if (t < 0.0f) t = 0.0f;
            else if (t > 1.0f) t = 1.0f;
            uint32_t color = blend_45deg_color(c_near, c_far, t);
            uint8_t fg_alpha = (uint8_t)((float)a_near + ((float)a_far - (float)a_near) * t);

            uint8_t alpha = (uint8_t)(fg_alpha * cov);
            if(slot != NULL && slot->pixels != NULL)
                slot->pixels[dy*r+dx] = (color & 0x00ffffff) | ((uint32_t)alpha << 24);
            if (alpha > 0 && !clipped) {
                draw_aa_pixel_int_ex(g, px, py, color, alpha);
            }
        }
    }
}

// 3D rounded rectangle function with anti-aliasing (non-floating point implementation)
void graph_round_3d(graph_t* g, int x, int y, int w, int h, int r, int rw, uint32_t color, bool reverse) {
    if(w <= 0 || h <= 0 || r < 0)
        return;
    // Limit radius to half of width/height
    if(r > w/2) r = w/2;
    if(r > h/2) r = h/2;
    if(rw > r/2) rw = r/2;

    // Calculate 3D effect colors
    uint32_t highlight_color;
    uint32_t deep_color;
    if(reverse) {
        deep_color = graph_get_bright_color(color);
        highlight_color = graph_get_dark_color(color);
    }
    else {
        highlight_color = graph_get_bright_color(color);
        deep_color = graph_get_dark_color(color);
    }

    // Draw highlight on top edge
    for(int i = 0; i < rw; i++) {
        int yy = y + i;
        if(yy >= 0 && yy < g->h) {
            for(int xx = x + r; xx < x + w - r; xx++) {
                graph_pixel(g, xx, yy, highlight_color);
            }
        }
    }

    // Draw highlight on left edge
    for(int i = 0; i < rw; i++) {
        int xx = x + i;
        if(xx >= 0 && xx < g->w) {
            for(int yy = y + r; yy < y + h - r; yy++) {
                graph_pixel(g, xx, yy, highlight_color);
            }
        }
    }

    // Draw shadow on bottom edge
    for(int i = 0; i < rw; i++) {
        int yy = y + h - 1 - i;
        if(yy >= 0 && yy < g->h) {
            for(int xx = x + r; xx < x + w - r; xx++) {
                graph_pixel(g, xx, yy, deep_color);
            }
        }
    }

    // Draw shadow on right edge
    for(int i = 0; i < rw; i++) {
        int xx = x + w - 1 - i;
        if(xx >= 0 && xx < g->w) {
            for(int yy = y + r; yy < y + h - r; yy++) {
                graph_pixel(g, xx, yy, deep_color);
            }
        }
    }

    // Draw rounded corners with anti-aliasing and 45-degree split (non-floating point implementation)

    // Top-left corner (all highlight)
    draw_round_corner_3d(g, x, y, r-1, r-1, r, rw, highlight_color, highlight_color, 1, 1, false);

    // Top-right corner (45-degree split: upper-left=highlight, lower-right=deep)
    draw_round_corner_3d(g, x+w-r, y, 0, r-1, r, rw, highlight_color, deep_color, 0, 1, false);

    // Bottom-left corner (45-degree split: upper-left=highlight, lower-right=deep)
    // Need swap_45deg because coordinates are mirrored
    draw_round_corner_3d(g, x, y+h-r, r-1, 0, r, rw, highlight_color, deep_color, 1, 0, true);

    // Bottom-right corner (all deep)
    draw_round_corner_3d(g, x+w-r, y+h-r, 0, 0, r, rw, deep_color, deep_color, 0, 0, false);
}

// 3D rounded rectangle function
void graph_fill_round_3d(graph_t* g, int x, int y, int w, int h, int r, int rw, uint32_t color, bool reverse) {
    if(w <= 0 || h <= 0 || r < 0)
        return;
    // Limit radius to half of width/height
    if(r > w/2) r = w/2;
    if(r > h/2) r = h/2;
    if(rw > r/2) rw = r/2;
    
    // Draw main rounded rectangle with base color
    graph_fill_round(g, x+rw, y+rw, w-2*rw, h-2*rw, r-rw, color);
    graph_round_3d(g, x, y, w, h, r, rw, color, reverse);
}

void graph_circle_3d(graph_t* g, int x, int y, int r, int rw, uint32_t color, bool reverse) {
    if(r <= 0 || rw <= 0 || g == NULL)
        return;
    if(rw > r/2) rw = r/2;

    // Calculate 3D effect colors
    uint32_t highlight_color;
    uint32_t deep_color;
    if(reverse) {
        deep_color = graph_get_bright_color(color);
        highlight_color = graph_get_dark_color(color);
    }
    else {
        highlight_color = graph_get_bright_color(color);
        deep_color = graph_get_dark_color(color);
    }

    uint8_t fg_alpha = (color >> 24) & 0xFF;

    // Ring edges: 1-pixel wide linear transition centered on the true radius,
    // same pixel-center distance model as graph_fill_circle (r +/- 0.5)
    float outer_radius = (float)r;
    float inner_radius = (float)(r - rw);

    // Calculate bounding box
    int32_t min_y = y - r - 1;
    int32_t max_y = y + r + 1;
    int32_t min_x = x - r - 1;
    int32_t max_x = x + r + 1;

    // Clip to canvas bounds
    if (min_y < 0) min_y = 0;
    if (max_y >= g->h) max_y = g->h - 1;
    if (min_x < 0) min_x = 0;
    if (max_x >= g->w) max_x = g->w - 1;

    // Apply clip rect constraint (like graph_fill_cpu)
    if(g->clip.w > 0 && g->clip.h > 0) {
        grect_t r = {min_x, min_y, max_x - min_x + 1, max_y - min_y + 1};
        if(!grect_insect(&g->clip, &r))
            return;
        min_x = r.x;
        min_y = r.y;
        max_x = r.x + r.w - 1;
        max_y = r.y + r.h - 1;
    }

    // Scan pixel by pixel
    for (int32_t py = min_y; py <= max_y; py++) {
        int32_t dy = py - y;
        int32_t dy_sq = dy * dy;

        for (int32_t px = min_x; px <= max_x; px++) {
            int32_t dx = px - x;
            float dist = sqrtf((float)(dx * dx + dy_sq));

            // Outer edge coverage
            float cov = outer_radius + 0.5f - dist;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;

            // Inner edge coverage (hollow part)
            if (inner_radius > 0.0f) {
                float cin = dist - (inner_radius - 0.5f);
                if (cin <= 0.0f) continue;
                if (cin < cov) cov = cin;
            }

            uint8_t alpha = (uint8_t)((float)fg_alpha * cov);
            if (alpha > 0) {
                // Blend highlight/deep across the light axis (top-left -> bottom-right),
                // smooth angular gradient over the whole ring
                float t = 0.5f + (float)(dx + dy) * 0.7071f / (float)(2 * r);
                if (t < 0.0f) t = 0.0f;
                else if (t > 1.0f) t = 1.0f;
                uint32_t pixel_color = blend_45deg_color(highlight_color, deep_color, t);
                draw_aa_pixel_int_ex(g, px, py, pixel_color, alpha);
            }
        }
    }
}

void graph_fill_circle_3d(graph_t* g, int x, int y, int r, int rw, uint32_t color, bool reverse) {
    if(r <= 0 || g == NULL)
        return;
    if(rw > r/2) rw = r/2;

    // Draw main filled circle with base color
    graph_fill_circle(g, x, y, r - rw, color);
    // Draw 3D border
    graph_circle_3d(g, x, y, r, rw, color, reverse);
}

void graph_semi_round_3d(graph_t* g, int x, int y, int w, int r, int rw, uint32_t color, bool reverse, bool top_half) {
    if(w <= 0 || r < 0)
        return;
    // Limit radius to half of width
    if(r > w/2) r = w/2;
    if(rw > r/2) rw = r/2;

    // Calculate 3D effect colors
    uint32_t highlight_color;
    uint32_t deep_color;
    if(reverse) {
        deep_color = graph_get_bright_color(color);
        highlight_color = graph_get_dark_color(color);
    }
    else {
        highlight_color = graph_get_bright_color(color);
        deep_color = graph_get_dark_color(color);
    }

    if(top_half) {
        // Top half: draw top edge
        // Draw highlight on top edge
        for(int i = 0; i < rw; i++) {
            int yy = y + i;
            if(yy >= 0 && yy < g->h) {
                for(int xx = x + r; xx < x + w - r; xx++) {
                    graph_pixel(g, xx, yy, highlight_color);
                }
            }
        }

        // Draw two top corners with anti-aliasing and 45-degree split
        // Top-left corner (all highlight)
        draw_round_corner_3d(g, x, y, r-1, r-1, r, rw, highlight_color, highlight_color, 1, 1, false);

        // Top-right corner (45-degree split: upper-left=highlight, lower-right=deep)
        draw_round_corner_3d(g, x+w-r, y, 0, r-1, r, rw, highlight_color, deep_color, 0, 1, false);
    } else {
        // Bottom half: draw bottom edge
        // Draw shadow on bottom edge
        for(int i = 0; i < rw; i++) {
            int yy = y + r - 1 - i;
            if(yy >= 0 && yy < g->h) {
                for(int xx = x + r; xx < x + w - r; xx++) {
                    graph_pixel(g, xx, yy, deep_color);
                }
            }
        }

        // Draw two bottom corners with anti-aliasing and 45-degree split
        // Bottom-left corner (45-degree split: upper-left=highlight, lower-right=deep)
        draw_round_corner_3d(g, x, y, r-1, 0, r, rw, highlight_color, deep_color, 1, 0, true);

        // Bottom-right corner (all deep)
        draw_round_corner_3d(g, x+w-r, y, 0, 0, r, rw, deep_color, deep_color, 0, 0, false);
    }
}

void graph_semi_fill_round_3d(graph_t* g, int x, int y, int w, int r, int rw, uint32_t color, bool reverse, bool top_half) {
    if(w <= 0 || r < 0)
        return;
    // Limit radius to half of width
    if(r > w/2) r = w/2;
    if(rw > r/2) rw = r/2;

    // Draw main semi rounded rectangle with base color
    // Fill area needs to align with border, border width is rw
    // Fill corner radius is r - rw
    if(top_half) {
        // Top half: fill starts from y+rw
        graph_semi_fill_round(g, x+rw, y+rw, w-2*rw, r-rw, color, top_half);
    } else {
        // Bottom half: fill starts from y, but corner radius is r-rw
        graph_semi_fill_round(g, x+rw, y, w-2*rw, r-rw, color, top_half);
    }
    graph_semi_round_3d(g, x, y, w, r, rw, color, reverse, top_half);
}

/**
 * Draw a ring (annulus) arc outline with specified start angle, end angle, radius and thickness
 * Only draws the outline (inner and outer arc lines), does not fill the ring area
 * @param g Graph context
 * @param cx Center X coordinate
 * @param cy Center Y coordinate
 * @param radius Outer radius of the ring
 * @param thickness Thickness of the ring (inner radius = radius - thickness)
 * @param start_angle Start angle in degrees (0-360, 0 is at 3 o'clock, counter-clockwise)
 * @param end_angle End angle in degrees (0-360)
 * @param color Ring color
 */
void graph_ring_arc(graph_t* g, int cx, int cy, int radius, int thickness, int rw,
                    int start_angle, int end_angle, uint32_t color) {
    if (g == NULL || radius <= 0 || thickness <= 0 || thickness > radius)
        return;

    int inner_radius = radius - thickness;
    if (inner_radius < 0) inner_radius = 0;

    // Draw outer arc (line width = 1)
    graph_arc(g, cx, cy, radius, rw, (float)start_angle, (float)end_angle, color);
    // Draw inner arc
    if (inner_radius > 0) {
        graph_arc(g, cx, cy, inner_radius, rw, (float)start_angle, (float)end_angle, color);
    }

    
    // Draw radial lines at start and end angles
    // graph_arc uses standard math angles (counter-clockwise from positive X)
    // Screen Y increases downward, so we negate sin: y = cy - r*sin(a)
    if((end_angle - start_angle) == 360)
        return;

    double start_rad = start_angle * M_PI / 180.0;
    double end_rad = end_angle * M_PI / 180.0;

    // Start angle radial line
    int x1 = cx + (int)(inner_radius * cos(start_rad) + 0.5);
    int y1 = cy - (int)(inner_radius * sin(start_rad) + 0.5);
    int x2 = cx + (int)(radius * cos(start_rad) + 0.5);
    int y2 = cy - (int)(radius * sin(start_rad) + 0.5);
    graph_wline(g, x1, y1, x2, y2, rw, color);

    // End angle radial line
    x1 = cx + (int)(inner_radius * cos(end_rad) + 0.5);
    y1 = cy - (int)(inner_radius * sin(end_rad) + 0.5);
    x2 = cx + (int)(radius * cos(end_rad) + 0.5);
    y2 = cy - (int)(radius * sin(end_rad) + 0.5);
    graph_wline(g, x1, y1, x2, y2, rw, color);
}

/**
 * Draw a filled ring (annulus) arc with specified start angle, end angle, radius and thickness
 * Fills the entire ring area between inner and outer radius
 * @param g Graph context
 * @param cx Center X coordinate
 * @param cy Center Y coordinate
 * @param radius Outer radius of the ring
 * @param thickness Thickness of the ring (inner radius = radius - thickness)
 * @param start_angle Start angle in degrees (0-360, 0 is at 3 o'clock, counter-clockwise)
 * @param end_angle End angle in degrees (0-360)
 * @param color Ring color
 */
void graph_fill_ring_arc(graph_t* g, int cx, int cy, int radius, int thickness,
                    int start_angle, int end_angle, uint32_t color) {
    if (g == NULL || radius <= 0 || thickness <= 0 || thickness > radius)
        return;

    uint8_t fg_alpha = (color >> 24) & 0xFF;

    int inner_radius = radius - thickness;
    if (inner_radius < 0) inner_radius = 0;

    // Outer and inner circle radius squared
    int32_t outer_r_sq = radius * radius;
    int32_t inner_r_sq = inner_radius * inner_radius;

    // Anti-aliasing boundary (expanded to 1 pixel width for smoother effect)
    int32_t outer_aa_sq = outer_r_sq + 2 * radius;  // (r + 1)^2
    int32_t inner_aa_sq = (inner_radius > 0) ? inner_r_sq - 2 * inner_radius + 1 : 0;  // (inner_r - 1)^2
    if (inner_aa_sq < 0) inner_aa_sq = 0;

    // Calculate bounding box (including anti-aliasing area)
    int min_x = cx - radius - 1;
    int max_x = cx + radius + 1;
    int min_y = cy - radius - 1;
    int max_y = cy + radius + 1;

    if (min_x < 0) min_x = 0;
    if (min_y < 0) min_y = 0;
    if (max_x >= g->w) max_x = g->w - 1;
    if (max_y >= g->h) max_y = g->h - 1;

    // Angle normalization
    float start_rad = start_angle * M_PI / 180.0;
    float end_rad = end_angle * M_PI / 180.0;

    int swap = 0;
    if (start_angle > end_angle) {
        swap = 1;
    }

    // Scan pixel by pixel
    for (int y = min_y; y <= max_y; y++) {
        int32_t dy = y - cy;
        int32_t dy_sq = dy * dy;

        for (int x = min_x; x <= max_x; x++) {
            int32_t dx = x - cx;
            int32_t dist_sq = dx * dx + dy_sq;

            // Completely outside anti-aliasing area, skip
            if (dist_sq > outer_aa_sq) continue;

            // Completely inside inner circle (hollow part), skip
            if (dist_sq < inner_aa_sq) continue;

            // Check angle range
            float angle = atan2f(-dy, dx);
            int in_range = 0;
            
            // Normalize angle to [0, 2*PI)
            while (angle < 0) angle += 2 * M_PI;
            while (angle >= 2 * M_PI) angle -= 2 * M_PI;
            
            if (swap) {
                // Swap case: range is start_rad to 2*PI or 0 to end_rad
                if (angle >= start_rad || angle <= end_rad) {
                    in_range = 1;
                }
            } else {
                // Normal case: range is start_rad to end_rad
                if (angle >= start_rad && angle <= end_rad) {
                    in_range = 1;
                }
            }
            
            if (!in_range) continue;

            uint8_t alpha = 0;

            // Outer edge anti-aliasing area
            if (dist_sq >= outer_r_sq && dist_sq <= outer_aa_sq) {
                int32_t range = outer_aa_sq - outer_r_sq;
                int32_t dist_from_outer = outer_aa_sq - dist_sq;
                // Use square function for smoother transition
                int32_t t = (dist_from_outer * 256) / range;
                int32_t smoothed = (t * t) / 256;
                alpha = (uint8_t)((fg_alpha * smoothed) / 256);
            }
            // Inner edge anti-aliasing area
            else if (dist_sq >= inner_aa_sq && dist_sq <= inner_r_sq) {
                int32_t range = inner_r_sq - inner_aa_sq;
                int32_t dist_from_inner = dist_sq - inner_aa_sq;
                // Use square function for smoother transition
                int32_t t = (dist_from_inner * 256) / range;
                int32_t smoothed = (t * t) / 256;
                alpha = (uint8_t)((fg_alpha * smoothed) / 256);
            }
            // Inside ring (completely between inner and outer circles)
            else if (dist_sq > inner_r_sq && dist_sq < outer_r_sq) {
                alpha = fg_alpha;
            }

            if (alpha > 0) {
                if (alpha >= 255) {
                    graph_pixel(g, x, y, (color & 0x00FFFFFF) | 0xFF000000);
                } else {
                    uint8_t r = (color >> 16) & 0xFF;
                    uint8_t gc = (color >> 8) & 0xFF;
                    uint8_t b = color & 0xFF;
                    graph_pixel_argb(g, x, y, alpha, r, gc, b);
                }
            }
        }
    }
}

/**
 * Draw a complete ring (full 360 degrees)
 * @param g Graph context
 * @param cx Center X coordinate
 * @param cy Center Y coordinate
 * @param radius Outer radius of the ring
 * @param thickness Thickness of the ring
 * @param color Ring color
 */
void graph_ring(graph_t* g, int cx, int cy, int radius, int thickness, int rw, uint32_t color) {
    graph_ring_arc(g, cx, cy, radius, thickness, rw, 0, 360, color);
}

/**
 * Draw a filled ring sector (pie chart style)
 * @param g Graph context
 * @param cx Center X coordinate
 * @param cy Center Y coordinate
 * @param radius Outer radius
 * @param thickness Thickness of the ring
 * @param start_angle Start angle in degrees
 * @param end_angle End angle in degrees
 * @param color Ring color
 */
void graph_ring_sector(graph_t* g, int cx, int cy, int radius, int thickness,
                       int start_angle, int end_angle, uint32_t color) {
    graph_fill_ring_arc(g, cx, cy, radius, thickness, start_angle, end_angle, color);
}
