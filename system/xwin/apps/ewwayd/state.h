#ifndef EWWAYD_STATE_H
#define EWWAYD_STATE_H
#include "server.h"
#include "damage.h"

enum { CLIENTS=16, OUTPUT_FDS=8, POOLS=4, BUFFERS=16, REGIONS=8, RECTS=32, CALLBACKS=16,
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
    int fd, received;
    struct { int fd; unsigned offset; } outgoing[OUTPUT_FDS];
    unsigned nfd,app,app_pid,app_uuid,start_id;
    uint64_t handshake,stalled;
    word input[1024], output[2048];
    unsigned used, queued;
    pool_t pools[POOLS];
    buffer_t buffers[BUFFERS], *pending;
    region_t regions[REGIONS], input_region, pending_input;
    int input_changed, attached;
    callback_t frames[CALLBACKS];
    word configs[CONFIGS], ping;
    unsigned outstanding;
    int configured, acknowledged, assigned, entered;
    damage_t damage;
    buffer_t *snapshot_source;
    int opaque;
    uint64_t callback_deadline;
    word *pixels;
    char title[64];
    int min_w,min_h,max_w,max_h;
    int next_min_w,next_min_h,next_max_w,next_max_h;
} connection_t;

int session_budget(connection_t *c,unsigned bytes,int popup);
int session_pool(unsigned bytes);
int session_expired(connection_t *c,uint64_t now);
void session_trace(const char *event,connection_t *c);
int update_outputs(peer_t *p,word surface,int *entered,int u,int v,int width,int height);
int popup_request(peer_t *p,unsigned k,unsigned op,const word *a,unsigned n);
void popup_clear(peer_t *p);
void selection_drop(peer_t *p);
int selection_request(peer_t *p,unsigned k,unsigned op,const word *a,unsigned n);
extern connection_t clients[CLIENTS];
extern int redraw, desktop_w, desktop_h;
extern damage_t scene_dirty;
void scene_damage(grect_t r);
void scene_damage_window(peer_t *p);
int scene_occluded(peer_t *p);
void scene_clip(graph_t *g,grect_t r);
#ifdef EW_P5_TRACE
extern unsigned frame_copies,frame_allocs,frame_loops,frame_idle;
#endif
void configure(peer_t *p,int w,int h,int resizing);
void scene_init(void);
void scene_finish(void);
void scene_paint(xwin_t *w,graph_t *g);
void scene_map(peer_t *p);
void scene_constrain(peer_t *p);
void scene_unmap(peer_t *p);
void scene_interactive(peer_t *p,int resize);
#endif
