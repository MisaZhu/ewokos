/* Uses only the public Wayland client API and scanner-generated xdg-shell. */
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include <ewoksys/klog.h>
#include <sys/mman.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

enum { WIDTH=320, HEIGHT=200, SIZE=4*WIDTH*HEIGHT };
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *shell;
static int configured, released, framed, closed, pong;

#define CHECK(e) do { if(!(e)) { klog("UPSTREAM_FAIL line=%d errno=%d\n", __LINE__, errno); return 1; } } while(0)

static void ping(void *data,struct xdg_wm_base *wm,uint32_t serial) {
    xdg_wm_base_pong(wm,serial);
    pong=1;
}
static const struct xdg_wm_base_listener wm_listener={.ping=ping};

static void global(void *data,struct wl_registry *r,uint32_t name,
                   const char *interface,uint32_t version) {
    if(!version) return;
    if(!strcmp(interface,wl_compositor_interface.name))
        compositor=wl_registry_bind(r,name,&wl_compositor_interface,1);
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

int main(void) {
    struct wl_display *display=wl_display_connect("/tmp/wayland-0");
    CHECK(display);
    struct wl_registry *registry=wl_display_get_registry(display);
    CHECK(registry && !wl_registry_add_listener(registry,&registry_listener,NULL));
    CHECK(wl_display_roundtrip(display)>=0 && compositor && shm && shell);
    klog("UPSTREAM_REGISTRY_OK\n");

    struct wl_surface *surface=wl_compositor_create_surface(compositor);
    CHECK(surface);
    struct xdg_surface *xdg=xdg_wm_base_get_xdg_surface(shell,surface);
    CHECK(xdg && !xdg_surface_add_listener(xdg,&surface_listener,NULL));
    struct xdg_toplevel *top=xdg_surface_get_toplevel(xdg);
    CHECK(top && !xdg_toplevel_add_listener(top,&top_listener,NULL));
    xdg_toplevel_set_title(top,"libwayland-client");
    wl_surface_commit(surface);
    CHECK(wl_display_roundtrip(display)>=0 && configured && pong);
    klog("UPSTREAM_CONFIGURE_OK\n");

    int fd=memfd_create("upstream",0);
    CHECK(fd>=0 && !ftruncate(fd,SIZE));
    uint32_t *pixels=mmap(NULL,SIZE,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    CHECK(pixels!=MAP_FAILED);
    const uint32_t color[]={0xff18bad0,0xfffd8050,0xff6554ce,0xfffad254};
    for(unsigned y=0;y<HEIGHT;y++)
        for(unsigned x=0;x<WIDTH;x++)
            pixels[y*WIDTH+x]=color[2*(y>=HEIGHT/2)+(x>=WIDTH/2)];
    CHECK(!munmap(pixels,SIZE));
    struct wl_shm_pool *pool=wl_shm_create_pool(shm,fd,SIZE);
    close(fd);
    CHECK(pool);
    struct wl_buffer *buffer=wl_shm_pool_create_buffer(pool,0,WIDTH,HEIGHT,WIDTH*4,
                                                       WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    CHECK(buffer && !wl_buffer_add_listener(buffer,&buffer_listener,NULL));
    struct wl_callback *frame=wl_surface_frame(surface);
    CHECK(frame && !wl_callback_add_listener(frame,&frame_listener,NULL));
    wl_surface_attach(surface,buffer,0,0);
    wl_surface_damage(surface,0,0,WIDTH,HEIGHT);
    wl_surface_commit(surface);
    while(!released || !framed) CHECK(!closed && wl_display_dispatch(display)>=0);
    wl_buffer_destroy(buffer);
    CHECK(wl_display_roundtrip(display)>=0);
    klog("UPSTREAM_FRAME_OK\n");
    while(!closed) CHECK(wl_display_dispatch(display)>=0);
    xdg_toplevel_destroy(top);
    xdg_surface_destroy(xdg);
    wl_surface_destroy(surface);
    xdg_wm_base_destroy(shell);
    wl_shm_destroy(shm);
    wl_compositor_destroy(compositor);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);
    return 0;
}
