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

/* displayd exposes a packed ARGB32 logical canvas even for a pitched or
 * rotated panel. It alone handles the physical scanout pitch and rotation. */
typedef struct {
    display_t display;
    graph_t *canvas;
    int left;
} head_t;
static head_t heads[DISP_MAX];
static grect_t outputs[DISP_MAX];
static int count, monitors, rotation, mouse=-1, keys=-1, mx, my;
static graph_t *desktop;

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
    if(keys>=0) close(keys);
    if(mouse>=0) close(mouse);
    for(int i=0;i<count;i++) close(heads[i].display.fd);
}

void native_finish(void) {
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
    if(keys<0 || mouse<0 || vfs_fcntl_wait(keys,KEYB_FCNTL_EVDEV,NULL)) goto fail;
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

void native_poll(void) {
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
        if(ox!=mx || oy!=my) redraw=1;
        xevent_t e={.type=XEVT_MOUSE,.state=m.state};
        e.value.mouse.x=mx; e.value.mouse.y=my;
        e.value.mouse.button=m.button;
        input_native(&e);
    }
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

int native_present(void) {
    for(int i=0;i<count;i++) if(display_busy(&heads[i].display)) return 1;
    scene_paint(NULL,desktop);
    cursor(desktop);
    for(int i=0;i<count;i++) {
        head_t *head=&heads[i];
        graph_t *g=head->canvas;
        if(g!=desktop)
            graph_blt(desktop,head->left,0,g->w,g->h,g,0,0,g->w,g->h);
        display_set_dirty(&head->display,NULL,0);
        int result=display_flush(&head->display,true);
        if(result) return result;
    }
    return 0;
}
