#ifndef NSH_LAYOUT_H
#define NSH_LAYOUT_H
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
int layout_add(int parent, const layout_style_t *style);
int layout_compute(int width, int height);
int layout_get(int id, int *x, int *y, int *w, int *h);

/* Signal IDs live across layout passes. Dirty consumes the pending flag. */
void signal_reset(void);
int signal_new(void);
int signal_touch(int id);
int signal_dirty(void);
#endif
