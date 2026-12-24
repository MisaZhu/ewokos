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

/* Decoration/Dock hit tests accept physical screen coordinates. */
peer_t *p17_hit_title(int x,int y);
int p17_dock_at(int x,int y);
int p17_context_paint(graph_t *g);
int p17_context_open(void);
int p17_context_mouse(int x,int y,int down);
int p17_context_key(unsigned code,int down,unsigned mods);
void p17_context_dismiss(void);
