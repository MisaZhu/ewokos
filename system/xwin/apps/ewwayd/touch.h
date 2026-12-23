#pragma once
#include "server.h"
#include "gk-input.h"

/* All input values after panel calibration are global logical coordinates. */
void touch_feed(gk_record_t r);
void touch_tick(void);
void touch_leave(peer_t *p);
void touch_abort(void);
int touch_active(void);
int touch_drag_target(int x,int y);
