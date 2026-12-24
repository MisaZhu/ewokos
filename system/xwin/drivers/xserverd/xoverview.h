#pragma once
#include "xserver.h"

void overview_toggle(x_t* x);
bool overview_mouse(x_t* x, const xevent_t* ev);
bool overview_key(x_t* x, int key, bool down);
bool overview_draw(x_t* x, uint32_t display);
int overview_bar_target(x_t* x, grect_t* highlight);
bool overview_active(uint32_t display);
