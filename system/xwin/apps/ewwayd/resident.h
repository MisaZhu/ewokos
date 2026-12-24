#pragma once
#include "resident-api.h"
#include "server.h"
void resident_tick(uint64_t now,int blocked);
void resident_finish(void);
void resident_child_close(void);
unsigned resident_active(void);
void resident_paint(graph_t *g,unsigned modules);
int resident_hit(unsigned modules,int x,int y,int *op,int *arg);
int resident_control(unsigned module,int enabled);
unsigned resident_requested(void);
/* policy supplied callbacks */
void shell_resident_state(resident_state_t *state);
void shell_resident_draw(graph_t *g,const resident_draw_t *d);
void shell_resident_reset(void);
int resident_selected(unsigned module,int *op,int *arg);
void resident_pointer(unsigned mask,int x,int y,int down);
void resident_tooltip(graph_t *g);
