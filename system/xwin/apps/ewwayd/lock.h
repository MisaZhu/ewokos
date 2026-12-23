#pragma once
#include "server.h"

int lock_active(void);
int lock_available(void);
int lock_start(void);
int lock_init(void);
void lock_finish(void);
void lock_paint(graph_t *g);
void lock_tap(int x,int y);
void lock_key(int ch);
void lock_forget(peer_t *p);
void input_reset_seat(void);
