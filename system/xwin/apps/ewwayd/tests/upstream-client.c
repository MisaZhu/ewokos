/* Uses only the public Wayland client API and scanner-generated xdg-shell. */
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include <ewoksys/klog.h>
#include <ewoksys/proc.h>
#include <sys/mman.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <stdio.h>

/* Keep serial regression markers and make progress visible in an SSH tty. */
/* wlsession has no tty. Never write stdout there, since the socket may
 * have reused an unoccupied stdio descriptor. */
static int serial_only,data_role,seat_name,done_count,scale_count;
int probe_data(struct wl_display *,struct wl_data_device_manager *,struct wl_seat *,
               struct wl_surface *,int,struct wl_compositor *,struct wl_shm *);
#define REPORT(...) do { klog(__VA_ARGS__); if(!serial_only) { printf(__VA_ARGS__); fflush(stdout); } } while(0)

enum { WIDTH=320, HEIGHT=200, SIZE=4*WIDTH*HEIGHT };
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *shell;
static int configured, released, framed, closed, pong;

#define CHECK(e) do { if(!(e)) { REPORT("UPSTREAM_FAIL line=%d errno=%d\n", __LINE__, errno); return 1; } } while(0)

static void ping(void *data,struct xdg_wm_base *wm,uint32_t serial) {
    xdg_wm_base_pong(wm,serial);
    pong=1;
}
static const struct xdg_wm_base_listener wm_listener={.ping=ping};

struct head {
    struct wl_output *output;
    int x,y,w,h,geometry,mode,entered;
};
static struct head heads[8];
static unsigned count;

static void geometry(void *data,struct wl_output *output,int x,int y,int mm_w,int mm_h,
                     int subpixel,const char *make,const char *model,int transform) {
    struct head *head=data;
    head->x=x; head->y=y; head->geometry=1;
}
static void mode(void *data,struct wl_output *output,uint32_t flags,int w,int h,int hz) {
    struct head *head=data;
    if(flags&WL_OUTPUT_MODE_CURRENT) {
        head->w=w; head->h=h; head->mode=w>0 && h>0;
    }
}
static void output_done(void *d,struct wl_output *o) { done_count++; }
static void output_scale(void *d,struct wl_output *o,int32_t scale) { if(scale==1) scale_count++; }
static const struct wl_output_listener output_listener={
    .geometry=geometry,.mode=mode,.done=output_done,.scale=output_scale
};
static void enter(void *data,struct wl_surface *surface,struct wl_output *output) {
    for(unsigned i=0;i<count;i++) if(heads[i].output==output) heads[i].entered=1;
}
static void leave(void *data,struct wl_surface *surface,struct wl_output *output) {
    for(unsigned i=0;i<count;i++) if(heads[i].output==output) heads[i].entered=0;
}
static const struct wl_surface_listener outputs_listener={.enter=enter,.leave=leave};

/* A real evdev press authorizes selection ownership. This client is both
 * source and recipient. Its descriptors make the full trip through the
 * compositor before the source callback writes anything. */
static int test_selection, has_keyboard, keymap_ok, sent, cancelled, offered;
static struct wl_seat *seat;
static struct wl_keyboard *keyboard;
static struct wl_surface *key_surface;
static uint32_t key_serial,button_serial;
static int test_grab,dismissed,presses,releases;
static struct wl_pointer *pointer;
static void pointer_enter(void *d,struct wl_pointer *p,uint32_t serial,struct wl_surface *s,
                          wl_fixed_t x,wl_fixed_t y) {}
static void pointer_leave(void *d,struct wl_pointer *p,uint32_t serial,struct wl_surface *s) {}
static void pointer_move(void *d,struct wl_pointer *p,uint32_t t,wl_fixed_t x,wl_fixed_t y) {}
static void pointer_button(void *d,struct wl_pointer *p,uint32_t serial,uint32_t t,
                           uint32_t button,uint32_t state) {
    if(state) { button_serial=serial; presses++; }
    else releases++;
}
static const struct wl_pointer_listener pointer_listener={
    .enter=pointer_enter,.leave=pointer_leave,.motion=pointer_move,.button=pointer_button
};
static struct wl_data_device_manager *manager;
static struct wl_data_device *device;
static struct wl_data_offer *offer, *selection;
static const char mime[]="text/plain;charset=utf-8";
static const char payload[]="Wayland \xE5\x89\xAA\xE8\xB4\xB4\xE6\x9D\xBF";
enum { PAGE_BYTES=4096 };

static void capabilities(void *data,struct wl_seat *s,uint32_t caps) {
    has_keyboard=!!(caps&WL_SEAT_CAPABILITY_KEYBOARD);
}
static void name_event(void *data,struct wl_seat *s,const char *name) { seat_name=!!name[0]; }
static const struct wl_seat_listener seat_listener={.capabilities=capabilities,.name=name_event};

static void keymap(void *data,struct wl_keyboard *kbd,uint32_t format,int fd,uint32_t size) {
    keymap_ok=format==WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size>0 && fd>=0;
    if(fd>=0) close(fd);
}
static void key_enter(void *data,struct wl_keyboard *kbd,uint32_t serial,
                      struct wl_surface *surface,struct wl_array *keys) {
    key_surface=surface;
}
static void key_leave(void *data,struct wl_keyboard *kbd,uint32_t serial,
                      struct wl_surface *surface) {
    key_surface=NULL;
    key_serial=0;
}
static void key_event(void *data,struct wl_keyboard *kbd,uint32_t serial,
                      uint32_t time,uint32_t key,uint32_t state) {
    if(key_surface && key==30 && state==WL_KEYBOARD_KEY_STATE_PRESSED) key_serial=serial;
}
static void modifiers(void *data,struct wl_keyboard *kbd,uint32_t serial,
                      uint32_t depressed,uint32_t latched,uint32_t locked,uint32_t group) {}
static const struct wl_keyboard_listener keyboard_listener={
    .keymap=keymap,.enter=key_enter,.leave=key_leave,.key=key_event,.modifiers=modifiers
};

static void source_send(void *data,struct wl_data_source *source,const char *type,int fd) {
    if(fd<0) return;
    if(!strcmp(type,mime)) {
        void *map=mmap(NULL,PAGE_BYTES,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
        if(map!=MAP_FAILED) {
            memcpy(map,payload,sizeof(payload));
            ((unsigned char *)map)[sizeof(payload)]=(unsigned char)(sent+1);
            if(!munmap(map,PAGE_BYTES)) sent++;
        }
    }
    close(fd);
}
static void source_cancelled(void *data,struct wl_data_source *source) { cancelled++; }
static const struct wl_data_source_listener source_listener={
    .send=source_send,.cancelled=source_cancelled
};

static void offer_mime(void *data,struct wl_data_offer *obj,const char *type) {
    if(obj==offer && !strcmp(type,mime)) offered++;
}
static const struct wl_data_offer_listener offer_listener={.offer=offer_mime};
static void data_offer(void *data,struct wl_data_device *device,struct wl_data_offer *obj) {
    offer=obj;
    wl_data_offer_add_listener(obj,&offer_listener,NULL);
}
static void selected(void *data,struct wl_data_device *device,struct wl_data_offer *obj) {
    selection=obj;
}
static const struct wl_data_device_listener device_listener={
    .data_offer=data_offer,.selection=selected
};

static int probe_selection(struct wl_display *display,struct wl_surface *surface) {
    CHECK(manager && seat && has_keyboard);
    device=wl_data_device_manager_get_data_device(manager,seat);
    CHECK(device && !wl_data_device_add_listener(device,&device_listener,NULL));
    keyboard=wl_seat_get_keyboard(seat);
    CHECK(keyboard && !wl_keyboard_add_listener(keyboard,&keyboard_listener,NULL));
    CHECK(wl_display_roundtrip(display)>=0 && keymap_ok && key_surface==surface);
    REPORT("UPSTREAM_KEY_READY\n");
    while(!key_serial) CHECK(!closed && wl_display_dispatch(display)>=0);
    CHECK(key_surface==surface);
    for(int i=0;i<2;i++) {
        struct wl_data_source *source=wl_data_device_manager_create_data_source(manager);
        CHECK(source && !wl_data_source_add_listener(source,&source_listener,NULL));
        wl_data_source_offer(source,mime);
        wl_data_device_set_selection(device,source,key_serial+1);
        CHECK(wl_display_roundtrip(display)>=0 && !selection && !offer);
        wl_data_device_set_selection(device,source,key_serial);
        CHECK(wl_display_roundtrip(display)>=0 && offer && selection==offer && offered==i+1);

        int fd=memfd_create("upstream-selection",0);
        CHECK(fd>=0 && !ftruncate(fd,PAGE_BYTES));
        wl_data_offer_receive(offer,mime,fd);
        CHECK(wl_display_roundtrip(display)>=0 && sent==i+1);
        const char *map=mmap(NULL,PAGE_BYTES,PROT_READ,MAP_SHARED,fd,0);
        CHECK(map!=MAP_FAILED && !memcmp(map,payload,sizeof(payload)));
        CHECK(!munmap((void*)map,PAGE_BYTES));
        close(fd);

        wl_data_device_set_selection(device,NULL,key_serial);
        CHECK(wl_display_roundtrip(display)>=0 && !selection && cancelled==i+1);
        wl_data_offer_destroy(offer);
        offer=NULL;
        wl_data_source_destroy(source);
        CHECK(wl_display_roundtrip(display)>=0);
    }
    /* Destruction of the active source also clears the offer, even when
     * the same client owns the keyboard focus and the selection. */
    struct wl_data_source *active=wl_data_device_manager_create_data_source(manager);
    CHECK(active && !wl_data_source_add_listener(active,&source_listener,NULL));
    wl_data_source_offer(active,mime);
    wl_data_device_set_selection(device,active,key_serial);
    CHECK(wl_display_roundtrip(display)>=0 && offer && selection==offer && offered==3);
    if(test_grab) {
        /* One descriptor per guest sendmsg. The sync response in front
         * of send #1 makes both descriptors compete for queue space. */
        struct wl_callback *sync=wl_display_sync(display);
        CHECK(sync);
        wl_callback_destroy(sync);
        int pair[2];
        for(int i=0;i<2;i++) {
            pair[i]=memfd_create("ordered-paste",0);
            CHECK(pair[i]>=0 && !ftruncate(pair[i],PAGE_BYTES));
            wl_data_offer_receive(offer,mime,pair[i]);
            CHECK(wl_display_flush(display)>=0);
        }
        usleep(250000); /* Source dispatch deliberately paused. */
        CHECK(wl_display_roundtrip(display)>=0 && sent==4);
        for(int i=0;i<2;i++) {
            unsigned char *map=mmap(NULL,PAGE_BYTES,PROT_READ,MAP_SHARED,pair[i],0);
            CHECK(map!=MAP_FAILED && !memcmp(map,payload,sizeof(payload)) &&
                  map[sizeof(payload)]==3+i);
            CHECK(!munmap(map,PAGE_BYTES) && !close(pair[i]));
        }
        REPORT("UPSTREAM_ORDERED_PASTE_OK\n");
    }
    wl_data_source_destroy(active);
    CHECK(wl_display_roundtrip(display)>=0 && !selection);
    wl_data_offer_destroy(offer);
    offer=NULL;
    CHECK(wl_display_roundtrip(display)>=0);
    REPORT("UPSTREAM_SOURCE_DROP_OK\n");
    REPORT("UPSTREAM_SELECTION_OK transfers=%d cancelled=%d\n",sent,cancelled);
    return 0;
}

static void global(void *data,struct wl_registry *r,uint32_t name,
                   const char *interface,uint32_t version) {
    if(!version) return;
    if(test_selection && !strcmp(interface,wl_seat_interface.name)) {
        seat=wl_registry_bind(r,name,&wl_seat_interface,data_role ? 4:1);
        if(seat) wl_seat_add_listener(seat,&seat_listener,NULL);
    }
    if(test_selection && !strcmp(interface,wl_data_device_manager_interface.name))
        manager=wl_registry_bind(r,name,&wl_data_device_manager_interface,data_role ? 3:1);
    if(!strcmp(interface,wl_output_interface.name) && count<8) {
        struct head *head=&heads[count++];
        head->output=wl_registry_bind(r,name,&wl_output_interface,data_role ? 2:1);
        if(head->output) wl_output_add_listener(head->output,&output_listener,head);
    }
    if(!strcmp(interface,wl_compositor_interface.name))
        compositor=wl_registry_bind(r,name,&wl_compositor_interface,data_role ? 4:1);
    if(!strcmp(interface,wl_shm_interface.name))
        shm=wl_registry_bind(r,name,&wl_shm_interface,1);
    if(!strcmp(interface,xdg_wm_base_interface.name)) {
        shell=wl_registry_bind(r,name,&xdg_wm_base_interface,1);
        if(shell) xdg_wm_base_add_listener(shell,&wm_listener,NULL);
    }
}
static void removed(void *data,struct wl_registry *r,uint32_t name) {}
static const struct wl_registry_listener registry_listener={global,removed};

static void configure(void *data,struct xdg_surface *surface,uint32_t serial) {
    xdg_surface_ack_configure(surface,serial);
    configured=1;
}
static void size_hint(void *data,struct xdg_toplevel *top,int32_t w,int32_t h,
                      struct wl_array *states) {}
static void close_window(void *data,struct xdg_toplevel *top) { closed=1; }
static void release(void *data,struct wl_buffer *buffer) { released=1; }
static void done(void *data,struct wl_callback *callback,uint32_t time) {
    framed=1;
    wl_callback_destroy(callback);
}
static const struct xdg_surface_listener surface_listener={.configure=configure};
static const struct xdg_toplevel_listener top_listener={.configure=size_hint,.close=close_window};
static const struct wl_buffer_listener buffer_listener={.release=release};
static const struct wl_callback_listener frame_listener={.done=done};

static int popup_size;
static void popup_configure(void *data,struct xdg_popup *popup,int32_t x,int32_t y,
                            int32_t width,int32_t height) {
    popup_size=(x==32 && y==32 && width==96 && height==48);
}
static void popup_done(void *data,struct xdg_popup *popup) { dismissed=1; }
static const struct xdg_popup_listener popup_listener={
    .configure=popup_configure,.popup_done=popup_done
};

static int probe_popup(struct wl_display *display,struct xdg_surface *parent) {
    enum { W=96,H=48,BYTES=W*H*4 };
    if(test_grab) {
        pointer=wl_seat_get_pointer(seat);
        CHECK(pointer && !wl_pointer_add_listener(pointer,&pointer_listener,NULL));
        CHECK(wl_display_roundtrip(display)>=0);
        REPORT("UPSTREAM_BUTTON_READY\n");
        while(!button_serial) CHECK(!closed && wl_display_dispatch(display)>=0);
    }
    struct xdg_positioner *position=xdg_wm_base_create_positioner(shell);
    CHECK(position);
    xdg_positioner_set_size(position,W,H);
    xdg_positioner_set_anchor_rect(position,16,16,16,16);
    xdg_positioner_set_anchor(position,XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT);
    xdg_positioner_set_gravity(position,XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    struct wl_surface *surface=wl_compositor_create_surface(compositor);
    CHECK(surface);
    struct xdg_surface *xdg=xdg_wm_base_get_xdg_surface(shell,surface);
    CHECK(xdg && !xdg_surface_add_listener(xdg,&surface_listener,NULL));
    struct xdg_popup *popup=xdg_surface_get_popup(xdg,parent,position);
    CHECK(popup && !xdg_popup_add_listener(popup,&popup_listener,NULL));
    if(test_grab) xdg_popup_grab(popup,seat,button_serial);
    xdg_positioner_destroy(position);
    configured=released=framed=0;
    wl_surface_commit(surface);
    CHECK(wl_display_roundtrip(display)>=0 && configured && popup_size);

    int fd=memfd_create("waytest-popup",0);
    CHECK(fd>=0 && !ftruncate(fd,BYTES));
    uint32_t *pixels=mmap(NULL,BYTES,PROT_WRITE|PROT_READ,MAP_SHARED,fd,0);
    CHECK(pixels!=MAP_FAILED);
    for(int i=0;i<W*H;i++) pixels[i]=0xffd72386;
    CHECK(!munmap(pixels,BYTES));
    struct wl_shm_pool *pool=wl_shm_create_pool(shm,fd,BYTES);
    close(fd);
    CHECK(pool);
    struct wl_buffer *buf=wl_shm_pool_create_buffer(pool,0,W,H,W*4,WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    CHECK(buf && !wl_buffer_add_listener(buf,&buffer_listener,NULL));
    struct wl_callback *frame=wl_surface_frame(surface);
    CHECK(frame && !wl_callback_add_listener(frame,&frame_listener,NULL));
    wl_surface_attach(surface,buf,0,0);
    wl_surface_damage(surface,0,0,W,H);
    wl_surface_commit(surface);
    while(!released || !framed) CHECK(!closed && wl_display_dispatch(display)>=0);
    REPORT("UPSTREAM_POPUP_OK\n");
    if(test_grab) {
        while(!dismissed) CHECK(!closed && wl_display_dispatch(display)>=0);
        CHECK(wl_display_roundtrip(display)>=0 && !closed && presses==1 && releases==1);
        REPORT("UPSTREAM_DISMISS_OK\n");
    } else sleep(4);
    wl_buffer_destroy(buf);
    xdg_popup_destroy(popup);
    xdg_surface_destroy(xdg);
    wl_surface_destroy(surface);
    CHECK(wl_display_roundtrip(display)>=0);
    REPORT("UPSTREAM_POPUP_DESTROY_OK\n");
    return 0;
}

int main(int argc,char **argv) {
    /* In the private native test image wlsession starts this probe after
     * dropping privileges. Run the unchanged compositor and its client as
     * that same user; the regular boot services cannot access its socket. */
    if(argc==2 && !strcmp(argv[1],"native")) {
        CHECK(getuid()>1);
        int child=fork();
        CHECK(child>=0);
        if(child) return proc_exec("/apps/ewwayd/ewwayd-real native");
        proc_detach();
        sleep(3);
        if(!access("/bin/waytest-data",F_OK)) {
            int pid=fork();
            CHECK(pid>=0);
            if(!pid) {
                proc_detach();
                sleep(1);
                return proc_exec("/bin/waytest data source serial");
            }
            return proc_exec("/bin/waytest data sink serial");
        }
        if(!access("/bin/waytest-grab",F_OK)) return proc_exec("/bin/waytest popup grab serial");
        return proc_exec("/bin/waytest popup selection serial");
    }
    serial_only=argc==4 && !strcmp(argv[3],"serial");
    test_grab=argc>=3 && !strcmp(argv[2],"grab");
    if(argc>=3 && !strcmp(argv[1],"data")) data_role=!strcmp(argv[2],"source") ? 1:2;
    test_selection=data_role || test_grab || (argc>=3 && !strcmp(argv[2],"selection"));
    struct wl_display *display=wl_display_connect("/tmp/wayland-0");
    CHECK(display);
    struct wl_registry *registry=wl_display_get_registry(display);
    CHECK(registry && !wl_registry_add_listener(registry,&registry_listener,NULL));
    CHECK(wl_display_roundtrip(display)>=0 && compositor && shm && shell);
    REPORT("UPSTREAM_REGISTRY_OK\n");

    struct wl_surface *surface=wl_compositor_create_surface(compositor);
    CHECK(surface && !wl_surface_add_listener(surface,&outputs_listener,NULL));
    struct xdg_surface *xdg=xdg_wm_base_get_xdg_surface(shell,surface);
    CHECK(xdg && !xdg_surface_add_listener(xdg,&surface_listener,NULL));
    struct xdg_toplevel *top=xdg_surface_get_toplevel(xdg);
    CHECK(top && !xdg_toplevel_add_listener(top,&top_listener,NULL));
    xdg_toplevel_set_title(top,"libwayland-client");
    wl_surface_commit(surface);
    CHECK(wl_display_roundtrip(display)>=0 && configured && pong);
    REPORT("UPSTREAM_CONFIGURE_OK\n");

    int fd=memfd_create("upstream",0);
    unsigned width=data_role==1 ? 2*HEIGHT:WIDTH,height=data_role==1 ? 2*WIDTH:HEIGHT;
    unsigned bytes=width*height*4;
    CHECK(fd>=0 && !ftruncate(fd,bytes));
    uint32_t *pixels=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    CHECK(pixels!=MAP_FAILED);
    const uint32_t color[]={0xff18bad0,0xfffd8050,0xff6554ce,0xfffad254};
    for(unsigned y=0;y<height;y++) for(unsigned x=0;x<width;x++) {
        uint32_t pixel=data_role ? color[data_role-1]:color[2*(y>=HEIGHT/2)+(x>=WIDTH/2)];
        /* A marker at (24,40) after 2x downsampling and inverse 90 degrees. */
        if(data_role==1 && x>=80 && x<112 && y>=height-96 && y<height-48) pixel=color[2];
        pixels[y*width+x]=pixel;
    }
    CHECK(!munmap(pixels,bytes));
    struct wl_shm_pool *pool=wl_shm_create_pool(shm,fd,bytes);
    close(fd);
    CHECK(pool);
    struct wl_buffer *buffer=wl_shm_pool_create_buffer(pool,0,width,height,width*4,
                                                       WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    CHECK(buffer && !wl_buffer_add_listener(buffer,&buffer_listener,NULL));
    struct wl_callback *frame=wl_surface_frame(surface);
    CHECK(frame && !wl_callback_add_listener(frame,&frame_listener,NULL));
    wl_surface_attach(surface,buffer,0,0);
    if(data_role==1) {
        wl_surface_set_buffer_scale(surface,2);
        wl_surface_set_buffer_transform(surface,WL_OUTPUT_TRANSFORM_270);
    }
    if(data_role) wl_surface_damage_buffer(surface,0,0,width,height);
    else wl_surface_damage(surface,0,0,WIDTH,HEIGHT);
    wl_surface_commit(surface);
    while(!released || !framed) CHECK(!closed && wl_display_dispatch(display)>=0);
    wl_buffer_destroy(buffer);
    if(data_role==1) {
        wl_surface_set_buffer_transform(surface,WL_OUTPUT_TRANSFORM_90);
        wl_surface_commit(surface);
    }
    CHECK(wl_display_roundtrip(display)>=0);
    CHECK(count);
    unsigned entered=0;
    for(unsigned i=0;i<count;i++) {
        struct head *h=&heads[i];
        CHECK(h->geometry && h->mode);
        if(h->entered) entered++;
        REPORT("UPSTREAM_OUTPUT %u x=%d y=%d w=%d h=%d entered=%d\n",i,h->x,h->y,h->w,h->h,h->entered);
    }
    CHECK(entered);
    REPORT("UPSTREAM_FRAME_OK\n");
    if(data_role) {
        CHECK(done_count && scale_count && seat_name && has_keyboard);
        return probe_data(display,manager,seat,surface,data_role,compositor,shm);
    }
    if(test_selection) CHECK(!probe_selection(display,surface));
    if(argc>1 && !strcmp(argv[1],"popup")) CHECK(!probe_popup(display,xdg));
    while(!closed) CHECK(wl_display_dispatch(display)>=0);
    if(test_grab) REPORT("UPSTREAM_GRAB_OK\n");
    xdg_toplevel_destroy(top);
    xdg_surface_destroy(xdg);
    wl_surface_destroy(surface);
    xdg_wm_base_destroy(shell);
    wl_shm_destroy(shm);
    wl_compositor_destroy(compositor);
    for(unsigned i=0;i<count;i++) wl_output_destroy(heads[i].output);
    if(device) wl_data_device_destroy(device);
    if(manager) wl_data_device_manager_destroy(manager);
    if(pointer) wl_pointer_destroy(pointer);
    if(keyboard) wl_keyboard_destroy(keyboard);
    if(seat) wl_seat_destroy(seat);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);
    return 0;
}
