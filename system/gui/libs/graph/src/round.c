#include <graph/graph.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>

#ifdef __cplusplus
extern "C" {
#endif

// Helper function: draw anti-aliased pixel (using integer alpha)
static inline void draw_aa_pixel_int(graph_t* g, int32_t x, int32_t y, uint32_t color, uint8_t alpha) {
    if (alpha <= 0) return;

    if (alpha >= 255) {
        graph_pixel(g, x, y, (color & 0x00FFFFFF) | 0xFF000000);
    } else {
        uint8_t r = (color >> 16) & 0xFF;
        uint8_t gc = (color >> 8) & 0xFF;
        uint8_t b = color & 0xFF;
        graph_pixel_argb(g, x, y, alpha, r, gc, b);
    }
}

// Dense corner coverage: 16x16 subpixel samples of the radial distance from the
// corner circle center (256 alpha levels, quantisation below one 8-bit step)
// instead of the old 4x4 grid (16 steps, visible stair-stepping on small radii).
// On the corner square this radial test is exactly the rounded-rect SDF the xwm
// corner mask / xlauncher inRound use, and the symmetric 16x16 offset grid
// coincides with the mask's subpixel grid so ring and corner-cut AA fringes
// align. Same algorithm/density as graph_round_3d so all rounded edges match.
static inline float round_disk_coverage(float px, float py, float radius) {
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

// Per-radius corner raster cache (same idea as graph_round_3d's): the 16x16 SDF
// coverage is paid once per (r, rw, color), then every frame / every mirrored
// corner just blits the cached alpha bytes. rw < 0 selects the solid fill corner
// (radius r); rw >= 0 selects the border ring (outer r + 0.5, inner r - rw). The
// half-pixel outer bulge keeps the ring fully covering the xwm alpha-mask cut at
// r (mask is applied after the ring), so the border survives the corner cut
// instead of being attenuated twice; same anchors as graph_round_3d.
typedef struct {
    int r, rw;
    uint32_t color;
    uint8_t* alpha;
} round_corner_cache_t;
static round_corner_cache_t round_cache[8];
static unsigned round_cache_evict;

static const uint8_t* round_corner_raster(int r, int rw, uint32_t color) {
    for (unsigned i = 0; i < 8; i++) {
        round_corner_cache_t* c = &round_cache[i];
        if (c->alpha != NULL && c->r == r && c->rw == rw && c->color == color)
            return c->alpha;
    }
    if (r <= 0 || r > 256)
        return NULL;
    round_corner_cache_t* slot = &round_cache[round_cache_evict++ % 8];
    free(slot->alpha);
    slot->alpha = calloc((size_t)r * r, 1);
    slot->r = r; slot->rw = rw; slot->color = color;
    if (slot->alpha == NULL)
        return NULL;
    uint8_t fg_alpha = (color >> 24) & 0xFF;
    float inner = (rw >= 0) ? (float)(r - rw) : 0.0f;
    if (inner < 0.0f)
        inner = 0.0f;
    for (int dy = 0; dy < r; dy++) {
        for (int dx = 0; dx < r; dx++) {
            float cov = (rw >= 0)
                ? round_disk_coverage((float)dx, (float)dy, (float)r + 0.5f)
                : round_disk_coverage((float)dx, (float)dy, (float)r);
            if (rw >= 0 && inner > 0.0f) {
                cov -= round_disk_coverage((float)dx, (float)dy, inner);
                if (cov < 0.0f)
                    cov = 0.0f;
            }
            slot->alpha[dy * r + dx] = (uint8_t)(fg_alpha * cov);
        }
    }
    return slot->alpha;
}

// Helper function: draw rounded corner using the cached SDF fill coverage.
static inline void draw_round_corner_fill(graph_t* g, int32_t corner_x, int32_t corner_y,
                                          int32_t cx, int32_t cy, int32_t r,
                                          uint32_t color, int mirror_x, int mirror_y) {
    const uint8_t* raster = round_corner_raster(r, -1, color);
    for (int32_t dy = 0; dy < r; dy++) {
        for (int32_t dx = 0; dx < r; dx++) {
            int px = corner_x + cx + (mirror_x ? -dx : dx);
            int py = corner_y + cy + (mirror_y ? -dy : dy);

            if (px < 0 || px >= g->w || py < 0 || py >= g->h)
                continue;

            uint8_t alpha = raster ? raster[dy * r + dx]
                : (uint8_t)(((color >> 24) & 0xFF) * round_disk_coverage((float)dx, (float)dy, (float)r));
            if (alpha > 0)
                draw_aa_pixel_int(g, px, py, color, alpha);
        }
    }
}

// Helper function: draw rounded corner border using the cached SDF ring coverage.
static inline void draw_round_corner_round(graph_t* g, int32_t corner_x, int32_t corner_y,
                                           int32_t cx, int32_t cy, int32_t r, int32_t rw,
                                           uint32_t color, int mirror_x, int mirror_y) {
    const uint8_t* raster = round_corner_raster(r, rw, color);
    for (int32_t dy = 0; dy < r; dy++) {
        for (int32_t dx = 0; dx < r; dx++) {
            int px = corner_x + cx + (mirror_x ? -dx : dx);
            int py = corner_y + cy + (mirror_y ? -dy : dy);

            if (px < 0 || px >= g->w || py < 0 || py >= g->h)
                continue;

            uint8_t alpha;
            if (raster) {
                alpha = raster[dy * r + dx];
            } else {
                float inner = (float)(r - rw);
                if (inner < 0.0f)
                    inner = 0.0f;
                float cov = round_disk_coverage((float)dx, (float)dy, (float)r + 0.5f);
                if (inner > 0.0f) {
                    cov -= round_disk_coverage((float)dx, (float)dy, inner);
                    if (cov < 0.0f)
                        cov = 0.0f;
                }
                alpha = (uint8_t)(((color >> 24) & 0xFF) * cov);
            }
            if (alpha > 0)
                draw_aa_pixel_int(g, px, py, color, alpha);
        }
    }
}

void graph_fill_round(graph_t* g, int32_t x, int32_t y,
        int32_t w, int32_t h,
        int32_t r, uint32_t color) {
    if(r <= 1) {
        graph_fill_rect(g, x, y, w, h, color);
        return;
    }
    // Limit radius to half of width/height
    if(r > w/2) r = w/2;
    if(r > h/2) r = h/2;

    // Draw main rectangle body (non-corner area)
    graph_fill_rect(g, x+r, y+r, w-r*2, h-r*2, color);

    // Fill the remaining rectangular areas
    // Top bar (between corners)
    graph_fill_rect(g, x+r, y, w-r*2, r, color);
    // Bottom bar (between corners)
    graph_fill_rect(g, x+r, y+h-r, w-r*2, r, color);
    // Left bar (between corners)
    graph_fill_rect(g, x, y+r, r, h-r*2, color);
    // Right bar (between corners)
    graph_fill_rect(g, x+w-r, y+r, r, h-r*2, color);

    // Draw four corners with anti-aliasing (scanline optimization, non-floating point)
    // Top-left corner
    draw_round_corner_fill(g, x, y, r-1, r-1, r, color, 1, 1);

    // Top-right corner
    draw_round_corner_fill(g, x+w-r, y, 0, r-1, r, color, 0, 1);

    // Bottom-left corner
    draw_round_corner_fill(g, x, y+h-r, r-1, 0, r, color, 1, 0);

    // Bottom-right corner
    draw_round_corner_fill(g, x+w-r, y+h-r, 0, 0, r, color, 0, 0);
}

void graph_round(graph_t* g, int32_t x, int32_t y,
        int32_t w, int32_t h,
        int32_t r, int32_t rw, uint32_t color) {
    if(r <= 1) {
        graph_rect(g, x, y, w, h, color);
        return;
    }
    // Limit radius to half of width/height
    if(r > w/2) r = w/2;
    if(r > h/2) r = h/2;
    if(rw > r/2) rw = r/2;

    // Draw straight edges
    for(int i = 0; i < rw; i++) {
        int yy = y + i;
        if(yy >= 0 && yy < g->h) {
            for(int xx = x + r; xx < x + w - r; xx++) {
                graph_pixel(g, xx, yy, color);
            }
        }
    }
    for(int i = 0; i < rw; i++) {
        int yy = y + h - 1 - i;
        if(yy >= 0 && yy < g->h) {
            for(int xx = x + r; xx < x + w - r; xx++) {
                graph_pixel(g, xx, yy, color);
            }
        }
    }
    for(int i = 0; i < rw; i++) {
        int xx = x + i;
        if(xx >= 0 && xx < g->w) {
            for(int yy = y + r; yy < y + h - r; yy++) {
                graph_pixel(g, xx, yy, color);
            }
        }
    }
    for(int i = 0; i < rw; i++) {
        int xx = x + w - 1 - i;
        if(xx >= 0 && xx < g->w) {
            for(int yy = y + r; yy < y + h - r; yy++) {
                graph_pixel(g, xx, yy, color);
            }
        }
    }

    // Draw four corners with anti-aliasing (scanline optimization, non-floating point)
    // Top-left corner
    draw_round_corner_round(g, x, y, r-1, r-1, r, rw, color, 1, 1);

    // Top-right corner
    draw_round_corner_round(g, x+w-r, y, 0, r-1, r, rw, color, 0, 1);

    // Bottom-left corner
    draw_round_corner_round(g, x, y+h-r, r-1, 0, r, rw, color, 1, 0);

    // Bottom-right corner
    draw_round_corner_round(g, x+w-r, y+h-r, 0, 0, r, rw, color, 0, 0);
}

void graph_semi_round(graph_t* g, int32_t x, int32_t y,
        int32_t w, int32_t r, int32_t rw, uint32_t color, bool top_half) {
    if(r <= 1) {
        if(top_half) {
            for(int i = 0; i < rw; i++) {
                int yy = y + i;
                if(yy >= 0 && yy < g->h) {
                    for(int xx = x; xx < x + w; xx++) {
                        graph_pixel(g, xx, yy, color);
                    }
                }
            }
        } else {
            for(int i = 0; i < rw; i++) {
                int yy = y + r - 1 - i;
                if(yy >= 0 && yy < g->h) {
                    for(int xx = x; xx < x + w; xx++) {
                        graph_pixel(g, xx, yy, color);
                    }
                }
            }
        }
        return;
    }
    // Limit radius to half of width
    if(r > w/2) r = w/2;
    if(rw > r/2) rw = r/2;

    if(top_half) {
        // Top half: draw top edge
        // Draw top edge
        for(int i = 0; i < rw; i++) {
            int yy = y + i;
            if(yy >= 0 && yy < g->h) {
                for(int xx = x + r; xx < x + w - r; xx++) {
                    graph_pixel(g, xx, yy, color);
                }
            }
        }

        // Draw two top corners with anti-aliasing
        // Top-left corner
        draw_round_corner_round(g, x, y, r-1, r-1, r, rw, color, 1, 1);

        // Top-right corner
        draw_round_corner_round(g, x+w-r, y, 0, r-1, r, rw, color, 0, 1);
    } else {
        // Bottom half: draw bottom edge
        // Draw bottom edge
        for(int i = 0; i < rw; i++) {
            int yy = y + r - 1 - i;
            if(yy >= 0 && yy < g->h) {
                for(int xx = x + r; xx < x + w - r; xx++) {
                    graph_pixel(g, xx, yy, color);
                }
            }
        }

        // Draw two bottom corners with anti-aliasing
        // Bottom-left corner
        draw_round_corner_round(g, x, y, r-1, 0, r, rw, color, 1, 0);

        // Bottom-right corner
        draw_round_corner_round(g, x+w-r, y, 0, 0, r, rw, color, 0, 0);
    }
}

void graph_semi_fill_round(graph_t* g, int32_t x, int32_t y,
        int32_t w, int32_t r, uint32_t color, bool top_half) {
    if(r <= 1) {
        graph_fill_rect(g, x, y, w, r, color);
        return;
    }
    // Limit radius to half of width
    if(r > w/2) r = w/2;

    if(top_half) {
        // Top half
        // Fill top bar (between corners)
        graph_fill_rect(g, x+r, y, w-r*2, r, color);

        // Draw two top corners with anti-aliasing
        // Top-left corner
        draw_round_corner_fill(g, x, y, r-1, r-1, r, color, 1, 1);

        // Top-right corner
        draw_round_corner_fill(g, x+w-r, y, 0, r-1, r, color, 0, 1);
    } else {
        // Bottom half
        // Fill bottom bar (between corners)
        graph_fill_rect(g, x+r, y, w-r*2, r, color);

        // Draw two bottom corners with anti-aliasing
        // Bottom-left corner
        draw_round_corner_fill(g, x, y, r-1, 0, r, color, 1, 0);

        // Bottom-right corner
        draw_round_corner_fill(g, x+w-r, y, 0, 0, r, color, 0, 0);
    }
}

#ifdef __cplusplus
}
#endif
