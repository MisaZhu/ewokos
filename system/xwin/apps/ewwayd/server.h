#ifndef EWWAYD_SERVER_H
#define EWWAYD_SERVER_H
#include "wire.h"
#include <x/xwin.h>

enum { DISPLAY=GESTURE+1, REGISTRY, SURFACE, XDG, TOP, POINTER, KEYBOARD, TOUCH,
       SYNC, REGION, POOL, BUFFER, FRAME, POSITIONER, POP_SURFACE, POP_XDG, POP_ROLE, POP_FRAME,
       DATA_SOURCE, DATA_DEVICE, DATA_OFFER, KINDS };

typedef struct peer {
    word id[KINDS];
    int x,y;
    unsigned w,h;
    int failed;
    word press_serial;
    struct connection *conn;
} peer_t;
extern peer_t *focus;
extern int native_mode, gk_mode;
void server_child_close(void);
word pointer_surface(peer_t *p,int *u,int *v);
void popup_paint(peer_t *p,graph_t *g);
int popup_hit(peer_t *p,int x,int y);
int popup_click(int x,int y);
void selection_focus(peer_t *old,peer_t *now);
int text_commit(peer_t *p,const char *utf8);
int text_action(peer_t *p,unsigned key);
int text_enabled(peer_t *p);
int text_preedit(peer_t *p,const char *utf8);
int remove_id(peer_t *p,word *id);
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
void input_popup_leave(peer_t *p);
void input_refresh(void);
#endif
