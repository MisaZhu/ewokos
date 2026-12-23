#ifndef EWWAYD_NATIVE_H
#define EWWAYD_NATIVE_H
#include "server.h"
#ifdef EWWAYD_GK_NATIVE
int native_stats(void);
#endif
int native_session(void);
int native_init(void);
void native_poll(void);
int native_present(void);
void native_finish(void);
void native_child_close(void);
int native_count(void);
int native_output(int i,int *x,int *y,int *w,int *h);
void input_native(xevent_t *ev);
#endif
