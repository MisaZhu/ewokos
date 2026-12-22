#pragma once
#include "xserver.h"

bool x_transition_active(void);
void x_motion_tiles(x_t* x, int from_pid, proto_t* in);
void x_motion_update(x_t* x, xwin_t* win, grect_t old, grect_t workspace, uint32_t state);
void x_motion_trim(void);
void x_motion_cancel(x_t* x);
bool x_motion_owns(xwin_t* win);
void x_motion_tick(x_t* x, uint32_t display);
bool x_motion_erase(x_t* x, uint32_t display, grect_t* damage);
bool x_motion_draw(x_t* x, uint32_t display, grect_t* damage, bool changed);

void x_slide_cancel(x_t* x);
void x_slide_begin(x_t* x, bool forward);
void x_slide_erase(x_t* x, uint32_t display, bool changed);
bool x_slide_draw(x_t* x, uint32_t display, grect_t* damage);
