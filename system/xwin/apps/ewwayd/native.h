#ifndef EWWAYD_NATIVE_H
#define EWWAYD_NATIVE_H
#include "server.h"
#ifdef EWWAYD_GK_NATIVE
int native_stats(void);
#endif
enum { DISPLAY_SLEEP=0x100, DISPLAY_WAKE };
void input_standby(int asleep);
void native_standby(int asleep);
int native_sleeping(void);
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
