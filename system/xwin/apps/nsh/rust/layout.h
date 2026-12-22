#ifndef NSH_LAYOUT_H
#define NSH_LAYOUT_H
#include <stdint.h>
/* All dimensions are pixels. row = 0 means column, 1 means row,
 * 2 means reverse row and -N means N equal grid columns (1..32).
 * align/justify: 0 default, 1 start, 2 center, 3 end.
 * justify also supports 4 space-between, 5 space-around, 6 space-evenly.
 * Edges are padding. Negative dimensions are percentages, zero means auto. Provide intrinsic text
 * dimensions for a label, zero for containers. */
typedef struct {
    int row, align, justify;
    float flex, gap, left, right, top, bottom, width, height, text_width, text_height;
    float ml,mr,mt,mb,minw,minh,maxw,maxh,absolute,x1,x2,y1,y2,scroll,wrap;
} layout_style_t;

/* Single UI thread. Add parents before children, with -1 for the root.
 * IDs last until reset. Compute before reading absolute window coordinates.
 * All functions return a nonnegative value on success or -1 on error. */
void layout_reset(void);
void layout_legacy_clear(void);
/* Discard all retained trees on runtime shutdown. */
void layout_clear(void);
int layout_add(int parent, const layout_style_t *style);
int layout_compute(int width, int height);
int layout_get(int id, int *x, int *y, int *w, int *h);

/* Patch input uses current slots, stable keys, and parent slots (-1 root).
 * Full sync requires every slot. On success returns the number of records
 * written into out (capacity count). On failure retry with full=1.
 * Caller owns disjoint buffers and serializes all layout calls. */
typedef struct { uint32_t slot, key; int32_t parent; layout_style_t style; } layout_row_t;
typedef struct { uint32_t slot; int32_t x,y,w,h; } layout_box_t;
typedef struct { uint32_t created,removed,moved,updated,rebuilds,measures; } layout_stats_t;
int32_t layout_patch(uint32_t surface, uint32_t pass, int32_t width, int32_t height,
                     uint32_t count, uint32_t full, const layout_row_t *rows,
                     uint32_t nrows, layout_box_t *out, layout_stats_t *stats);
void layout_release(uint32_t surface);

/* Signal IDs live across layout passes. Dirty consumes the pending flag. */
void signal_reset(void);
int signal_new(void);
int signal_touch(int id);
int signal_dirty(void);
#endif
