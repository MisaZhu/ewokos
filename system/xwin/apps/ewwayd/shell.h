#pragma once
#include "server.h"
extern int native_mode;
extern int gk_mode;
static inline int shell_enabled(void) { return native_mode || gk_mode; }
void input_child_close(void);
void shell_init(void);
void shell_finish(void);
void shell_background(graph_t *g);
void shell_paint(graph_t *g);
int shell_mouse(int x,int y,int down);
int shell_key(unsigned code,int down,unsigned mods);
void shell_focus(peer_t *p);
void shell_cycle(void);
int shell_app(const char *name);
