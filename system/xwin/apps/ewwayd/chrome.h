#pragma once
#include "dpi.h"
#include "state.h"

/* Shell layout uses dp. The scene and all client rectangles stay physical.
 * Map both edges so fractional scale never leaves a gap between neighbours. */
static inline int ui_width(void) { return ui_logical(desktop_w-1)+1; }
static inline int ui_height(void) { return ui_logical(desktop_h-1)+1; }
static inline int bar_height(void) { return dpi_active() ? 44:40; }
static inline int title_height(void) {
    return dpi_active() ? dp(dpi_large() ? 44:34):TITLE;
}
static inline int top_margin(void) { return dp(dpi_active() ? 48:44); }
static inline int dock_margin(void) { return dp(dpi_active() ? 88:96); }

static inline grect_t ui_bounds(int x,int y,int w,int h) {
    return (grect_t){dp(x),dp(y),dp(x+w)-dp(x),dp(y+h)-dp(y)};
}
static inline void ui_round(graph_t *g,int x,int y,int w,int h,int r,word color) {
    grect_t a=ui_bounds(x,y,w,h);
    graph_fill_round(g,a.x,a.y,a.w,a.h,dp(r),color);
}
static inline void ui_rect(graph_t *g,int x,int y,int w,int h,word color) {
    grect_t a=ui_bounds(x,y,w,h);
    graph_fill_rect(g,a.x,a.y,a.w,a.h,color);
}
static inline void ui_circle(graph_t *g,int x,int y,int r,word color) {
    graph_fill_circle(g,dp(x),dp(y),dp(r),color);
}
void chrome_touch(int x,int y,int active);
