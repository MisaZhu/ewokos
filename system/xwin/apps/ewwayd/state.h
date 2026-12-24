#ifndef EWWAYD_STATE_H
#define EWWAYD_STATE_H
#include "server.h"
#include "damage.h"

enum { LINKS=16, CLIENTS=32, WINDOWS=12, OUTPUT_FDS=8, POOLS=16, BUFFERS=32, REGIONS=8, RECTS=32, CALLBACKS=16,
       CONFIGS=64, TITLE=24, MAX_SIDE=4096, MAX_POOL=16*1024*1024 };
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
    unsigned scale,transform,w,h;
    word *raw;
    int dirty;
} mapping_t;
typedef struct {
    mapping_t map;
    int x,y,w,h,ack,attached,frame,dismissed,grab,entered;
    word *pixels,serial;
    buffer_t *pending;
} popup_t;

enum { ROLE_XDG=1, ROLE_DRAG, ROLE_CURSOR };
enum { WM_NORMAL, WM_MAX, WM_FULL, WM_LEFT, WM_RIGHT, WM_TILED };
/* links[] owns sockets, shared objects and wire queues. clients[] holds the
 * independent surface slots used by the scene; owner points back to a link.
 * Only the link owns its fd. The window copies it as a liveness marker. */
typedef struct connection {
    struct connection *owner;
    int resident_id;
    int mode, minimized, workspace, previous, head, initial_state, sent_minimized;
    grect_t normal;
    grect_t tile;
    int tab_hidden,tab_count,tab_index,tab_group,tile_choice,layout_head;

    char app_id[80];
    peer_t *parent;
    int modal;
    peer_t peer;
    positioner_t positioner;
    popup_t popup;
    mapping_t map;
    unsigned version[GESTURE+1];
    word sources[8];
    word text_token;
    word desktop_nonce,desktop_revision;
    word theme_nonce,theme_revision;
    word selection_serial, offered, offers[8];
    int fd, received;
    struct { int fd; unsigned offset; } outgoing[OUTPUT_FDS];
    unsigned nfd,app,app_pid,app_uuid,start_id,settings_authorized;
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
    word *sprite;
    int off_x,off_y,pending_dx,pending_dy;
    uint64_t callback_deadline;
    word *pixels;
    char title[64];
    int min_w,min_h,max_w,max_h;
    int next_min_w,next_min_h,next_max_w,next_max_h;
} connection_t;

int mapped_snapshot(connection_t *c,mapping_t *m,buffer_t *b,word **pixels,
                    unsigned *width,unsigned *height,int popup);
int session_budget(connection_t *c,unsigned bytes,int popup);
int session_pool(unsigned bytes);
int session_expired(connection_t *c,uint64_t now);
void session_trace(const char *event,connection_t *c);
int update_outputs(peer_t *p,word surface,int *entered,int u,int v,int width,int height);
int popup_request(peer_t *p,unsigned k,unsigned op,const word *a,unsigned n);
void popup_clear(peer_t *p);
int desktop_request(peer_t *p,const word *a,unsigned n);
void desktop_publish(void);
void selection_drop(peer_t *p);
int object_available(peer_t *p,word id);
peer_t *auxiliary(peer_t *link,word surface,unsigned role);
peer_t *drag_image(void);
void image_damage(peer_t *p);
int drag_active(void);
void drag_cancel(void);
void drag_unmap(peer_t *p,word surface);
void drag_motion(int x,int y,int up);
void drag_tick(uint64_t now);
peer_t *input_drag_origin(peer_t *link,word surface,word serial);
int selection_request(peer_t *p,unsigned k,word id,unsigned op,const word *a,unsigned n);
extern connection_t clients[CLIENTS],links[LINKS];
void scene_state(peer_t *p,int op);
int scene_visible(peer_t *p);
void scene_parent(peer_t *p);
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
