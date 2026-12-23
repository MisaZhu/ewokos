#include "state.h"
#include "native.h"
#include <displayman/displayman.h>
#include <ewoksys/keydef.h>
#include <ewoksys/session.h>
#include <ewoksys/vfs.h>
#include <keyb/keyb.h>
#include <tinyjson/tinyjson.h>
#include <fcntl.h>
#include <stdlib.h>
#include <ewoksys/kernel_tic.h>

/* displayd exposes a packed ARGB32 logical canvas even for a pitched or
 * rotated panel. It alone handles the physical scanout pitch and rotation. */
typedef struct {
    display_t display;
    graph_t *canvas;
    int left;
    damage_t pending;
    unsigned failures;
    uint64_t retry;
#ifdef EW_P5_TRACE
    uint64_t since;
#endif
} head_t;
static head_t heads[DISP_MAX];
static grect_t outputs[DISP_MAX];
static int count, monitors, rotation, mouse=-1, keys=-1, mx, my;
static graph_t *desktop;
static int cursor_changed;
static void move_cursor(void) {
    cursor_changed=1;
    if(!redraw) redraw=2;
}

#ifdef EWWAYD_GK_NATIVE
#include "gk-input.h"
#include <ewoksys/kernel_tic.h>
#include <hid/hid_touchpad.h>
#include <sys/shm.h>
#include <stdio.h>

static int touch=-1,pad=-1,mouse_bt=-1,keys_bt=-1,hidden;
static gk_touch_t panel={.primary=-1};

int native_stats(void) {
    /* Logical pixels only. Never flush or attach to an input service. */
    const char *dev=displayman_get_dev("/dev/displayman",0);
    if(!dev || native_session()) return 1;
    display_t d={.fd=open(dev,O_RDONLY)};
    if(d.fd<0) return 1;
    int w,h,bpp,sz=0;
    int id=vfs_shm(d.fd,&sz);
    if(id<0 || display_info(&d,&w,&h,&bpp) || w<=0 || h<=0 || w>16384 || h>16384 ||
       sz<=0 || (uint64_t)w*h*4>(unsigned)sz) {
        close(d.fd);
        return 1;
    }
    const word *pixels=shmat(id,NULL,0);
    close(d.fd);
    if(!pixels || pixels==(void*)-1) return 1;
    unsigned hash=2166136261u,nonblack=0;
    unsigned bar=0,dock=0,notes=0,body=0,calc=0,buttons=0,quad[4]={0},popup=0;
    unsigned nsh=0,plus=0,minus=0,red=0,orange=0;
    for(int i=0;i<w*h;i++) {
        word rgb=pixels[i]&0xffffff;
        if(rgb) nonblack++;
        switch(rgb) {
        case 0x152539: bar+=i<40*w; break;
        case 0xf7f9fc:
            dock+=i/w>=h-85 && i/w<h-13 && i%w>=w/2-80 && i%w<w/2+80;
            break;
        case 0xfff1cb: notes++; break;
        case 0xfffefa: body++; break;
        case 0x182840: calc++; break;
        case 0x2b405d: buttons++; break;
        case 0x18bad0: quad[0]++; break;
        case 0xfd8050: quad[1]++; break;
        case 0x6554ce: quad[2]++; break;
        case 0xfad254: quad[3]++; break;
        case 0xd72386: popup++; break;
        case 0xf4f5f7: nsh++; break;
        case 0x1f883d: plus++; break;
        case 0xcf222e: minus++; break;
        case 0xe24555: red++; break;
        case 0xed8538: orange++; break;
        }
        hash=(hash^rgb)*16777619u;
    }
    shmdt((void*)pixels);
    printf("WL_CAPTURE w=%d h=%d nonblack=%u hash=%08x bar=%u dock=%u "
           "notes=%u body=%u calc=%u keys=%u quad=%u,%u,%u,%u popup=%u "
           "nsh=%u plus=%u minus=%u red=%u orange=%u\n",
           w,h,nonblack,hash,bar,dock,notes,body,calc,buttons,
           quad[0],quad[1],quad[2],quad[3],popup,nsh,plus,minus,red,orange);
    fflush(stdout);
    return 0;
}

static int open_panel(void) {
    json_var_t *cfg=json_parse_file("/etc/x/xtouch-himax.json");
    if(!cfg) return -1;
    panel.xmax=json_get_int_def(cfg,"x_max",0);
    panel.ymax=json_get_int_def(cfg,"y_max",0);
    panel.xoff=json_get_int_def(cfg,"x_offset",0);
    panel.yoff=json_get_int_def(cfg,"y_offset",0);
    panel.xrev=json_get_bool_def(cfg,"x_rev",false);
    panel.yrev=json_get_bool_def(cfg,"y_rev",false);
    panel.swap=json_get_bool_def(cfg,"xy_switch",false);
    json_var_unref(cfg);
    if(panel.xmax<=0 || panel.xmax>65535 || panel.ymax<=0 || panel.ymax>65535 ||
       panel.xoff< -65535 || panel.xoff>65535 || panel.yoff< -65535 || panel.yoff>65535)
        return -1;
    return open("/dev/touch0",O_RDONLY|O_NONBLOCK);
}

static void close_extra(void) {
    if(touch>=0) close(touch);
    if(pad>=0) close(pad);
    if(mouse_bt>=0) close(mouse_bt);
    if(keys_bt>=0) close(keys_bt);
    touch=pad=mouse_bt=keys_bt=-1;
}
#endif

int native_session(void) {
    session_info_t user;
    return session_get_by_name("misa",&user) || user.uid<=1 || user.gid<=1 ||
           getuid()!=(uid_t)user.uid || getgid()!=(gid_t)user.gid ? -1:0;
}

int native_count(void) { return monitors; }
int native_output(int i,int *x,int *y,int *w,int *h) {
    if(i<0 || i>=monitors) return -1;
    *x=outputs[i].x; *y=outputs[i].y;
    *w=outputs[i].w; *h=outputs[i].h;
    return 0;
}

void native_child_close(void) {
#ifdef EWWAYD_GK_NATIVE
    close_extra();
#endif
    if(keys>=0) close(keys);
    if(mouse>=0) close(mouse);
    for(int i=0;i<count;i++) close(heads[i].display.fd);
}

void native_finish(void) {
#ifdef EWWAYD_GK_NATIVE
    close_extra();
#endif
    if(keys>=0) close(keys);
    if(mouse>=0) close(mouse);
    mouse=keys=-1;
    if(count>1 && desktop) graph_free(desktop);
    desktop=NULL;
    while(count) display_close(&heads[--count].display);
    monitors=0;
}

int native_init(void) {
    fsinfo_t info;
    if(!native_session() && vfs_get_by_name("/dev/x",&info)!=0) {
        klog("WL_NATIVE uid=%d xdev=absent\n",getuid());
    } else return -1;
    desktop_w=desktop_h=0;
    for(int i=0;i<DISP_MAX;i++) {
        head_t *head=&heads[count];
        const char *dev=displayman_get_dev("/dev/displayman",i);
        if(!dev || !dev[0]) continue;
        if(display_open(dev,i,&head->display)) goto fail;
        count++;
        int w,h,bpp;
        if(display_info(&head->display,&w,&h,&bpp) || w<=0 || h<=0 ||
                w>16384-desktop_w || h>16384 || (bpp!=32 && bpp!=16)) goto fail;
        desktop_h=h>desktop_h ? h:desktop_h;
        if((uint64_t)(desktop_w+w)*desktop_h>32u*1024*1024) goto fail;
        head->canvas=display_fetch_graph(&head->display);
        if(!head->canvas || head->canvas->w!=w || head->canvas->h!=h) goto fail;
        head->left=desktop_w;
        outputs[monitors++]=(grect_t){desktop_w,0,w,h};
        desktop_w+=w;
    }
    if(!count) goto fail;
    desktop=count==1 ? heads[0].canvas:graph_new(NULL,desktop_w,desktop_h);
    if(!desktop || !desktop->buffer) goto fail;
    json_var_t *config=json_parse_file("/etc/display.json");
    if(config) {
        rotation=json_get_int_def(config,"rotate",0);
        /* Two logical monitors on the virt machine's single ramfb. */
        if(count==1 && desktop_w>=2 && json_get_int_def(config,"wayland_split",0)==2) {
            int half=desktop_w/2;
            outputs[0].w=half;
            outputs[monitors++]=(grect_t){half,0,desktop_w-half,desktop_h};
        }
        json_var_unref(config);
    }
    for(int i=0;i<monitors;i++)
        klog("WL_OUTPUT %d x=%d w=%d h=%d\n",i,outputs[i].x,outputs[i].w,outputs[i].h);
    keys=open("/dev/keyb0",O_RDONLY|O_NONBLOCK);
    mouse=open("/dev/mouse0",O_RDONLY|O_NONBLOCK);
#ifdef EWWAYD_GK_NATIVE
    touch=open_panel();
    pad=open("/dev/touchpad0",O_RDONLY|O_NONBLOCK);
    mouse_bt=open("/dev/mouse1",O_RDONLY|O_NONBLOCK);
    keys_bt=open("/dev/keyb1",O_RDONLY|O_NONBLOCK);
    klog("WL_GK_INPUT touch=%d pad=%d mouse=%d,%d keys=%d,%d\n",
         touch,pad,mouse,mouse_bt,keys,keys_bt);
    if(touch<0 && pad<0 && mouse<0 && mouse_bt<0) goto fail;
#else
    if(keys<0 || mouse<0 || vfs_fcntl_wait(keys,KEYB_FCNTL_EVDEV,NULL)) goto fail;
#endif
    mx=desktop_w/2; my=desktop_h/2;
    redraw=1;
    return 0;
fail:
    klog("WL_NATIVE_FAILED heads=%d keys=%d mouse=%d errno=%d\n",count,keys,mouse,errno);
    native_finish();
    return -1;
}

static int clamp(int a,int size) { return a<0 ? 0:a>=size ? size-1:a; }

/* Invert displayd's rotation for the virt tablet's physical coordinates.
 * Relative motion and wheel frames carry no absolute coordinates. */
static void position(mouse_evt_t *m) {
    if(m->type==MOUSE_TYPE_ABS) {
        int u=clamp(m->x,32768),v=clamp(m->y,32768);
        if(count==1) {
            int tmp=u;
            switch(rotation) {
            case G_ROTATE_90: u=v; v=32767-tmp; break;
            case G_ROTATE_180: u=32767-u; v=32767-v; break;
            case G_ROTATE_270: u=32767-v; v=tmp; break;
            }
        }
        mx=u*desktop_w/32768;
        my=v*desktop_h/32768;
    } else {
        mx=clamp(mx+m->x,desktop_w);
        my=clamp(my+m->y,desktop_h);
    }
    for(int i=0;i<count;i++) {
        head_t *head=&heads[i];
        if(mx<head->left+head->canvas->w) {
            my=clamp(my,head->canvas->h);
            break;
        }
    }
}

#ifdef EWWAYD_GK_NATIVE
/* USB and Bluetooth drivers each expose a snapshot of translated characters.
 * Read independently: libkeyb's key state is global to the process. */
static void key_snapshot(int fd,uint8_t previous[KEYB_EVT_MAX]) {
    uint8_t current[KEYB_EVT_MAX]={0};
    int n=read(fd,current,sizeof(current));
    if(n<0) return;
    for(int i=0;i<n;i++) {
        if(!current[i] || memchr(previous,current[i],KEYB_EVT_MAX)) continue;
        xevent_t e={.type=XEVT_IM,.state=XIM_STATE_PRESS};
        e.value.im.value=current[i];
        input_native(&e);
    }
    memcpy(previous,current,sizeof(current));
}

static void pointer_event(int state,int button) {
    xevent_t e={.type=XEVT_MOUSE,.state=state};
    e.value.mouse.x=mx;
    e.value.mouse.y=my;
    e.value.mouse.button=button;
    input_native(&e);
}

static void finger(int x,int y,int state) {
    if(x>=0 && y>=0) { mx=x; my=y; }
    if(!hidden) move_cursor();
    hidden=1;
    pointer_event(state==GK_DOWN ? MOUSE_STATE_DOWN:
                  state==GK_DRAG ? MOUSE_STATE_DRAG:MOUSE_STATE_UP,MOUSE_BUTTON_LEFT);
}

static void touchpad(const touchpad_evt_t *r) {
    static int id=-1,last_x,last_y,button,travel;
    static uint64_t began;
    if(r->contact_count>HID_TOUCHPAD_MAX_CONTACTS) return;
    int next=r->buttons&1 ? MOUSE_BUTTON_LEFT:r->buttons&2 ? MOUSE_BUTTON_RIGHT:
             r->buttons&4 ? MOUSE_BUTTON_MID:0;
    if(next!=button) {
        if(button) pointer_event(MOUSE_STATE_UP,button);
        if(next) pointer_event(MOUSE_STATE_DOWN,next);
        button=next;
        travel=100;
    }
    const touchpad_contact_t *c=r->contacts;
    if(r->contact_count!=1 || !c->tip || !c->confidence) {
        if(!r->contact_count && id>=0 && !button && travel<10 && kernel_tic_ms(0)-began<300) {
            pointer_event(MOUSE_STATE_DOWN,MOUSE_BUTTON_LEFT);
            pointer_event(MOUSE_STATE_UP,MOUSE_BUTTON_LEFT);
        }
        id=-1;
        return;
    }
    if(id!=c->id) {
        id=c->id;
        began=kernel_tic_ms(0);
        travel=button ? 100:0;
    } else {
        int dx=(c->x-last_x)*desktop_w/(r->x_max ? r->x_max:desktop_w);
        int dy=(c->y-last_y)*desktop_h/(r->y_max ? r->y_max:desktop_h);
        travel+=abs(dx)+abs(dy);
        if(dx || dy) {
            mx=clamp(mx+dx,desktop_w);
            my=clamp(my+dy,desktop_h);
            move_cursor();
            pointer_event(button ? MOUSE_STATE_DRAG:MOUSE_STATE_MOVE,button);
        }
    }
    last_x=c->x;
    last_y=c->y;
}

static void poll_board(void) {
    static uint8_t previous[2][KEYB_EVT_MAX];
    if(keys>=0) key_snapshot(keys,previous[0]);
    if(keys_bt>=0) key_snapshot(keys_bt,previous[1]);
    gk_record_t r;
    for(int n=0;touch>=0 && n<44 && read(touch,&r,sizeof(r))==sizeof(r);n++)
        gk_record(&panel,r,desktop_w,desktop_h,finger);
    for(int i=0;i<2;i++) {
        int fd=i ? mouse_bt:mouse;
        mouse_evt_t m;
        for(int n=0;fd>=0 && n<16 && mouse_read(fd,&m);n++) {
            if(panel.dragging) continue;
            int ox=mx,oy=my;
            position(&m);
            if(hidden || ox!=mx || oy!=my) move_cursor();
            hidden=0;
            pointer_event(m.state,m.button);
        }
    }
    touchpad_evt_t report;
    for(int n=0;pad>=0 && n<16 && read(pad,&report,sizeof(report))==sizeof(report);n++) {
        if(panel.dragging) continue;
        if(hidden) move_cursor();
        hidden=0;
        touchpad(&report);
    }
}
#endif

void native_poll(void) {
#ifdef EWWAYD_GK_NATIVE
    poll_board();
#else
    for(unsigned batch=0;batch<8;batch++) {
        keyb_evt_t events[KEYB_EVT_MAX];
        uint8_t codes[KEYB_EVT_MAX];
        int n=keyb_read_evdev(keys,events,KEYB_EVT_MAX,codes);
        if(!n) break;
        for(int i=0;i<n;i++) if(codes[i]) {
            xevent_t e={.type=XEVT_IM,.state=events[i].state};
            e.value.im.evdev=codes[i];
            input_native(&e);
        }
    }
    mouse_evt_t m;
    for(unsigned batch=0;batch<16 && mouse_read(mouse,&m);batch++) {
        int ox=mx,oy=my;
        position(&m);
        if(ox!=mx || oy!=my) move_cursor();
        xevent_t e={.type=XEVT_MOUSE,.state=m.state};
        e.value.mouse.x=mx; e.value.mouse.y=my;
        e.value.mouse.button=m.button;
        input_native(&e);
    }
#endif
}

static void cursor(graph_t *g) {
    /* A clipped software cursor in logical coordinates. */
    for(int y=0;y<22 && my+y<g->h;y++) {
        int width=y<15 ? 1+y*2/3:3;
        int start=y<15 ? 0:4+(y-15)/2;
        for(int x=start;x<start+width && mx+x<g->w;x++)
            graph_set_pixel(g,mx+x,my+y,
                x==start || x==start+width-1 || y==14 || y==21 ? 0xff101820:0xffffffff);
    }
}

/* Keep accepted heads out of a retry. Pending damage is expressed in
 * physical head-local logical pixels, including both sides of a seam. */
static void stage_damage(head_t *head,grect_t r) {
    r.x-=head->left;
    damage_add(&head->pending,r,head->canvas->w,head->canvas->h);
}

static int push_head(head_t *head,uint64_t now) {
    graph_t *g=head->canvas;
    damage_t *d=&head->pending;
    if(now<head->retry || display_busy(&head->display)) return 1;
    if(d->n>DISPLAY_DIRTY_MAX || !display_ctrl(&head->display)) d->full=1;
    damage_expand(d,g->w,g->h);
    if(g!=desktop) for(unsigned j=0;j<d->n;j++) {
        grect_t r=d->rect[j];
        graph_blt(desktop,head->left+r.x,r.y,r.w,r.h,g,r.x,r.y,r.w,r.h);
    }
    if(display_set_dirty(&head->display,d->rect,d->n)<0 && display_ctrl(&head->display))
        return -1;
    /* Synchronous IPC preserves driver error reporting. The busy check
     * above avoids waiting through a known in-flight presentation. */
    return display_flush(&head->display,true);
}

/* Keep cursor pixels separate from the composition snapshot. A motion
 * across the wallpaper requires no window redraw or font calls. */
static word saved[22][12];
static grect_t cursor_rect;
static void cursor_copy(int restore) {
    grect_t r=cursor_rect;
    for(int y=0;y<r.h;y++) {
        word *line=desktop->buffer+(r.y+y)*desktop->w+r.x;
        if(restore) memcpy(line,saved[y],r.w*4);
        else memcpy(saved[y],line,r.w*4);
    }
}

#ifdef EW_P5_TRACE
static uint64_t trace_us(void) {
    uint64_t ns;
    return !kernel_tic_nsec(&ns) ? ns/1000:kernel_tic_ms(0)*1000;
}
#endif

int native_present(void) {
    if(count==1 && !heads[0].display.cache_g && display_busy(&heads[0].display))
        return 1;
    if(redraw==1) scene_dirty.full=1;
#ifdef EW_P5_FULL
    if(scene_dirty.n || cursor_changed) scene_dirty.full=1;
#endif
    damage_expand(&scene_dirty,desktop_w,desktop_h);
#ifdef EW_P5_TRACE
    static unsigned seq;
    seq++;
    unsigned area=0;
    uint64_t begin=trace_us();
#endif
    if(scene_dirty.n || cursor_changed) cursor_copy(1);
    for(unsigned j=0;j<scene_dirty.n;j++) {
        grect_t r=scene_dirty.rect[j];
        scene_clip(desktop,r);
#ifdef EW_P5_TRACE
        area+=r.w*r.h;
#endif
        for(int i=0;i<count;i++) stage_damage(&heads[i],r);
    }
    if(scene_dirty.n || cursor_changed) {
        grect_t last=cursor_rect;
        cursor_rect=intersection((grect_t){mx,my,12,22},(grect_t){0,0,desktop_w,desktop_h});
#ifdef EWWAYD_GK_NATIVE
        if(hidden) cursor_rect=(grect_t){0};
#endif
        if(cursor_rect.w) {
            cursor_copy(0);
            cursor(desktop);
        }
        if(cursor_changed) for(int i=0;i<count;i++) {
            stage_damage(&heads[i],last);
            stage_damage(&heads[i],cursor_rect);
        }
        cursor_changed=0;
    }
#ifdef EW_P5_TRACE
    unsigned compose_us=(unsigned)(trace_us()-begin);
#endif
    scene_dirty=(damage_t){0};
    redraw=2; /* Only pending heads need retry unless new damage arrives. */
    int waiting=0;
    for(int i=0;i<count;i++) {
        head_t *head=&heads[i];
        damage_t *d=&head->pending;
        if(!d->n && !d->full) continue;
        uint64_t now=kernel_tic_ms(0);
#ifdef EW_P5_TRACE
        if(!head->since) head->since=now;
#endif
        int status=push_head(head,now);
#ifdef EW_P5_TRACE
        /* Pixels accepted for this head, not a panel bandwidth counter. */
        unsigned output_px=0;
        if(!status) for(unsigned j=0;j<d->n;j++) output_px+=d->rect[j].w*d->rect[j].h;
        klog("P5_FRAME seq=%u out=%d t_ms=%llu rects=%u copy=%u alloc=%u area=%u output_px=%u compose_us=%u wait_ms=%u flush_ms=%u result=%d loops=%u idle=%u\n",
             seq,i,(unsigned long long)now,d->full ? 1:d->n,frame_copies,frame_allocs,area,output_px,compose_us,
             (unsigned)(now-head->since),(unsigned)(kernel_tic_ms(0)-now),status,frame_loops,frame_idle);
        if(!status) head->since=0;
#endif
        if(!status) {
            *d=(damage_t){0};
            head->retry=head->failures=0;
        } else {
            waiting=1;
            if(status<0) {
                if(!head->failures) klog("EWWAYD_OUTPUT_FAILED head=%d rc=%d\n",i,status);
                if(head->failures<5) head->failures++;
                head->retry=now+(8u<<head->failures);
                d->full=1;
            }
        }
    }
#ifdef EW_P5_TRACE
    frame_copies=frame_allocs=frame_loops=frame_idle=0;
#endif
    return waiting;
}
