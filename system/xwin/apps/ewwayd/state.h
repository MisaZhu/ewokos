#ifndef EWWAYD_STATE_H
#define EWWAYD_STATE_H
#include "server.h"

enum { CLIENTS=8, POOLS=4, BUFFERS=16, REGIONS=8, RECTS=32, CALLBACKS=16,
       CONFIGS=64, TITLE=24, MAX_SIDE=2048, MAX_POOL=16*1024*1024 };
typedef struct {
    word id;
    unsigned char *data;
    unsigned size, refs;
} pool_t;
typedef struct {
    word id;
    pool_t *pool;
    unsigned offset,w,h,stride,format;
} buffer_t;
typedef struct {
    word id;
    unsigned count;
    struct { int x,y,w,h,add; } ops[RECTS];
} region_t;
typedef struct { word id; int committed; } callback_t;

typedef struct {
    int w,h,ax,ay,aw,ah,anchor,gravity,adjust,ox,oy;
} positioner_t;
typedef struct {
    int x,y,w,h,ack,attached,frame,dismissed,grab,entered;
    word *pixels,serial;
    buffer_t *pending;
} popup_t;

/* A connection supports a toplevel and a transient popup. Resource ids for recyclable
 * objects are independent of storage slots (destroyed pools can stay mapped). */
typedef struct connection {
    peer_t peer;
    positioner_t positioner;
    popup_t popup;
    char mime[128];
    int source_used;
    word selection_serial, offered, offers[8];
    int fd, received, outgoing;
    word input[1024], output[2048];
    unsigned used, queued, fd_offset;
    pool_t pools[POOLS];
    buffer_t buffers[BUFFERS], *pending;
    region_t regions[REGIONS], input_region, pending_input;
    int input_changed, attached;
    callback_t frames[CALLBACKS];
    word configs[CONFIGS], ping;
    unsigned outstanding;
    int configured, acknowledged, assigned, entered;
    word *pixels;
    char title[64];
    int min_w,min_h,max_w,max_h;
    int next_min_w,next_min_h,next_max_w,next_max_h;
} connection_t;

int update_outputs(peer_t *p,word surface,int *entered,int u,int v,int width,int height);
int popup_request(peer_t *p,unsigned k,unsigned op,const word *a,unsigned n);
void popup_clear(peer_t *p);
void selection_drop(peer_t *p);
int selection_request(peer_t *p,unsigned k,unsigned op,const word *a,unsigned n);
extern connection_t clients[CLIENTS];
extern int redraw, desktop_w, desktop_h;
void configure(peer_t *p,int w,int h,int resizing);
void scene_init(void);
void scene_finish(void);
void scene_paint(xwin_t *w,graph_t *g);
void scene_map(peer_t *p);
void scene_constrain(peer_t *p);
void scene_unmap(peer_t *p);
void scene_interactive(peer_t *p,int resize);
#endif
