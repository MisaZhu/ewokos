#pragma once
#include "state.h"

extern peer_t *wm_stack[CLIENTS];
extern int wm_count, wm_space, wm_overview;

peer_t *wm_modal(peer_t *p);
void wm_insert(peer_t *p);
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
