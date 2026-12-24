#pragma once
#include "state.h"

extern peer_t *wm_stack[CLIENTS];
extern int wm_count, wm_space, wm_overview;

void wm_layers(peer_t **layers);
peer_t *wm_modal(peer_t *p);
void wm_insert(peer_t *p);
void wm_fit_float(peer_t *p);
void wm_limit_float(peer_t *p,int *width,int *height);
void wm_remove(peer_t *p);
void wm_layout(peer_t *p,int mode,int output);
int wm_output_at(int x);
grect_t wm_output(int i);
grect_t wm_bounds(peer_t *p);
void wm_switch(int space,int move);
void wm_toggle(void);
int wm_key(unsigned code,unsigned mods);
int wm_pick(int x,int y);
grect_t wm_card(int i);
int wm_full_at(int x,int y);

enum { WM_SPACES=10, WM_FLOAT=0, WM_TILE=1, WM_SCROLL=2, WM_SMART=3 };
extern int wm_spaces,wm_modes[WM_SPACES],wm_ratios[WM_SPACES];
int wm_set_spaces(int count);
int wm_set_mode(int mode);
int wm_direction(int dx,int dy,int swap);
int wm_float_toggle(void);
int wm_step(int delta);
void wm_reflow(peer_t *reveal);
void wm_detach(peer_t *p);
int wm_snap_pair(peer_t *p,int head,int side,grect_t *preview);
int wm_divider_hit(int x,int y);
int wm_divider_drag(int x,int y,int down);
void wm_divider_cancel(void);
void wm_divider_paint(graph_t *g);
void wm_track(peer_t *p,int add);
int wm_next_tab(void);
