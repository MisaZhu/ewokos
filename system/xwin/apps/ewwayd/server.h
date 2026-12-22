#ifndef EWWAYD_SERVER_H
#define EWWAYD_SERVER_H
#include "wire.h"
#include <x/xwin.h>

enum { DISPLAY=GLOBALS, REGISTRY, SURFACE, XDG, TOP, POINTER, KEYBOARD,
       SYNC, REGION, POOL, BUFFER, FRAME, KINDS };

typedef struct peer {
    word id[KINDS];
    int x,y;
    unsigned w,h;
    int failed;
    word press_serial;
    struct connection *conn;
} peer_t;
extern peer_t *focus;
word next_serial(void);
int create(peer_t *p,unsigned kind,word id);
int queue(peer_t *p,word id,unsigned op,const word *args,unsigned n);
/* Takes ownership even on failure. */
int queue_fd(peer_t *p,word id,unsigned op,const word *args,unsigned n,int fd);
peer_t *hit_test(int x,int y);
int desktop_mouse(int x,int y,int down);
void desktop_cancel(void);
void set_focus(peer_t *p);

int input_bind(peer_t *p);
int input_request(peer_t *p,unsigned kind,unsigned op,const word *a,unsigned n);
void input_init(xwin_t *w);
void input_focus(peer_t *old,peer_t *now);
void input_leave(peer_t *p);
void input_refresh(void);
#endif
