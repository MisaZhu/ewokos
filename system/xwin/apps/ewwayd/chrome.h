#pragma once
#include "dpi.h"
#include "state.h"
#include "theme.h"
#include "p17.h"
int p17_titles_hidden(void);
int p17_dock_visible(void);

/* Preserve the native default's distinct title, bar and panel tones.
 * A custom swatch wins even when based on the default theme. */
static inline int classic_bar(void) {
    const ew_theme_t *t=theme_current();
    return t->id==EW_DEFAULT && t->bg==0xfff6f8fc;
}
static inline word bar_ink(void) { return classic_bar() ? 0xfff5f9ff:theme_current()->ink; }
static inline word bar_card(void) { return classic_bar() ? 0xff344863:theme_current()->surface; }
static inline word chrome_accent(void) {
    const ew_theme_t *t=theme_current();
    return t->id==EW_DEFAULT && t->accent==0xff2462be ? 0xff246bd3:t->accent;
}
static inline word chrome_paper(void) {
    const ew_theme_t *t=theme_current();
    if(classic_bar()) return 0xfff7f9fc;
    return t->id==EW_DARK && t->bg==0xff192b40 ? 0xff1d2c40:t->bg;
}
static inline word chrome_shadow(void) { return (theme_current()->shadow<<24)|0xb1727; }

/* Shell layout uses dp. The scene and all client rectangles stay physical.
 * Map both edges so fractional scale never leaves a gap between neighbours. */
static inline int ui_width(void) { return ui_logical(desktop_w-1)+1; }
static inline int ui_height(void) { return ui_logical(desktop_h-1)+1; }
static inline int bar_height(void) {
    return p17_mode_current()==1 ? 34:p17_mode_current()==2 ? 52:dpi_active() ? 44:40;
}
static inline int tile_gap(void) {
    return dp(!p17_enabled() || p17_mode_current()==2 ? 12:p17_mode_current()==1 ? 8:10);
}
/* Reserve both sides of the largest focus stroke. The top and bottom
 * already have at least four dp outside client and title rectangles. */
static inline grect_t framed_bounds(grect_t r) {
    int inset=dp(2);
    if(p17_enabled() && r.w>2*inset) { r.x+=inset; r.w-=2*inset; }
    return r;
}
static inline int title_height(void) {
    if(p17_mode_current()==1) return dp(36);
    if(p17_mode_current()==2) return dp(52);
    return dpi_active() ? dp(dpi_large() ? 44:34):TITLE;
}
static inline int tile_title_height(void) { return p17_titles_hidden() ? 0:title_height(); }
static inline int top_margin(void) { return dp(bar_height()+4); }
static inline int dock_margin(void) { return dp(p17_mode_current()==1 ? 4:p17_mode_current()==2 ? 100:dpi_active() ? 88:96); }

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
