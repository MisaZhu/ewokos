/* Two separate processes. Only upstream-generated client APIs touch the wire. */
#include <wayland-client.h>
#include <ewoksys/klog.h>
#include <sys/mman.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>

#define CHECK(x) do { if(!(x)) { klog("UPSTREAM_FAIL data=%d\n",__LINE__); _exit(1); } } while(0)
enum { PAGE=4096, COPY=WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY,
       MOVE=WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE };
static const char *const types[]={"text/plain;charset=utf-8","text/uri-list","application/octet-stream"};
static const char *const values[]={"Aé中🙂","file:///home/misa/example.txt\r\n","\x01\x02\x03"};
static int source,repeat,attempt,enters,transferred;
static struct wl_display *connection;
static struct wl_surface *surface,*icon;
static struct wl_buffer *sprite;
static struct wl_data_device_manager *manager;
static struct wl_data_device *device;
static struct wl_data_source *clipboard,*drag;
static struct wl_data_offer *selection,*hover,*new_offer;
static unsigned offered,actions;
static int transfer[3]={-1,-1,-1};

static int index_of(const char *type) {
    for(int i=0;i<3;i++) if(!strcmp(type,types[i])) return i;
    return -1;
}

static void send_data(void *d,struct wl_data_source *s,const char *type,int fd) {
    int i=index_of(type);
    CHECK(i>=0 && fd>=0 && ((s==clipboard && i!=1) || (s==drag && i==1)));
    char *map=mmap(NULL,PAGE,PROT_WRITE|PROT_READ,MAP_SHARED,fd,0);
    CHECK(map!=MAP_FAILED);
    memcpy(map,values[i],strlen(values[i])+1);
    CHECK(!munmap(map,PAGE) && !close(fd));
    klog("P9_SENT %d\n",i);
}
static void target(void *d,struct wl_data_source *s,const char *type) {
    CHECK(s==drag && (!type || index_of(type)==1));
}
static void cancelled(void *d,struct wl_data_source *s) {
    CHECK(s==drag);
    wl_data_source_destroy(s);
    drag=NULL;
    klog("P9_CANCELLED %d\n",attempt);
}
static void dropped(void *d,struct wl_data_source *s) {
    CHECK(s==drag && (attempt==1 || attempt==2));
    klog("P9_PERFORMED %d\n",attempt);
}
static void finished(void *d,struct wl_data_source *s) {
    CHECK(s==drag && (attempt==1 || attempt==2));
    wl_data_source_destroy(s);
    drag=NULL;
    klog("P9_FINISHED %d\n",attempt);
}
static void action(void *d,struct wl_data_source *s,uint32_t a) {
    CHECK(s==drag && (a==(attempt==2 ? MOVE:COPY) || !a));
}
static const struct wl_data_source_listener source_events={
    .target=target,.send=send_data,.cancelled=cancelled,.dnd_drop_performed=dropped,
    .dnd_finished=finished,.action=action
};

static struct wl_data_source *make_source(void) {
    struct wl_data_source *s=wl_data_device_manager_create_data_source(manager);
    CHECK(s && !wl_data_source_add_listener(s,&source_events,NULL));
    for(int i=0;i<3;i++) wl_data_source_offer(s,types[i]);
    wl_data_source_offer(s,types[1]); /* no duplicate advertisements */
    return s;
}

static void receive(struct wl_data_offer *offer,const char *type,int slot) {
    CHECK(transfer[slot]<0);
    int fd=memfd_create("p9-upstream",0);
    CHECK(fd>=0 && !ftruncate(fd,PAGE));
    wl_data_offer_receive(offer,type,fd);
    /* One SCM_RIGHTS per guest sendmsg. */
    CHECK(wl_display_flush(connection)>=0);
    transfer[slot]=fd;
}
static int ready(int i) {
    if(transfer[i]<0) return 0;
    char *p=mmap(NULL,PAGE,PROT_READ,MAP_SHARED,transfer[i],0);
    CHECK(p!=MAP_FAILED);
    int ok=!memcmp(p,values[i],strlen(values[i])+1);
    CHECK(!munmap(p,PAGE));
    return ok;
}
static void release_fd(int i) {
    CHECK(!close(transfer[i]));
    transfer[i]=-1;
}

static void offered_type(void *d,struct wl_data_offer *o,const char *type) {
    int i=index_of(type);
    CHECK(o==new_offer && i>=0 && !(offered&(1u<<i)));
    offered|=1u<<i;
}
static void action_list(void *d,struct wl_data_offer *o,uint32_t mask) {
    CHECK(o==new_offer && mask==(COPY|MOVE));
    actions=mask;
}
static void chosen(void *d,struct wl_data_offer *o,uint32_t a) {
    CHECK(!source && o==hover && a==(enters==2 ? MOVE:COPY));
    klog("P9_ACCEPTED %d\n",enters);
}
static const struct wl_data_offer_listener offer_events={
    .offer=offered_type,.source_actions=action_list,.action=chosen
};
static void announced(void *d,struct wl_data_device *dev,struct wl_data_offer *o) {
    offered=actions=0;
    new_offer=o;
    CHECK(!wl_data_offer_add_listener(o,&offer_events,NULL));
}
static void selected(void *d,struct wl_data_device *dev,struct wl_data_offer *o) {
    if(selection) wl_data_offer_destroy(selection);
    selection=o;
    if(!o) return;
    CHECK(o==new_offer && offered==7 && !actions);
    if(source) klog("P9_OWNER\n");
    else if(!transferred) {
        receive(o,"text/unadvertised",0);
        release_fd(0);
        receive(o,types[0],0);
    }
}
static void entered(void *d,struct wl_data_device *dev,uint32_t serial,
                    struct wl_surface *s,wl_fixed_t x,wl_fixed_t y,struct wl_data_offer *o) {
    CHECK(s==surface && x>=0 && y>=0 && o==new_offer && offered==7 && actions==(COPY|MOVE));
    hover=o;
    if(source) return;
    enters++;
    if(enters==4) {
        klog("P9_SINK_DISCONNECT\n");
        _exit(0);
    }
    wl_data_offer_accept(o,serial,types[1]);
    wl_data_offer_set_actions(o,COPY|MOVE,enters==2 ? MOVE:COPY);
}
static void leave(void *d,struct wl_data_device *dev) {
    if(hover) wl_data_offer_destroy(hover);
    hover=NULL;
}
static void motion(void *d,struct wl_data_device *dev,uint32_t ms,wl_fixed_t x,wl_fixed_t y) {
    CHECK(hover);
    if(!source && enters==1) klog("P9_MOTION\n");
}
static void drop(void *d,struct wl_data_device *dev) {
    CHECK(!source && hover && (enters==1 || enters==2));
    receive(hover,types[1],1);
}
static const struct wl_data_device_listener device_events={
    .data_offer=announced,.selection=selected,.enter=entered,.leave=leave,.motion=motion,.drop=drop
};

static void keymap(void *d,struct wl_keyboard *k,uint32_t format,int fd,uint32_t size) {
    CHECK(size && fd>=0 && !close(fd));
}
static void key_enter(void *d,struct wl_keyboard *k,uint32_t serial,struct wl_surface *s,struct wl_array *keys) {}
static void key_leave(void *d,struct wl_keyboard *k,uint32_t serial,struct wl_surface *s) {
    if(selection) {
        /* A stale offer must not trigger send, even if the client still
         * holds the proxy across loss of focus or a desktop lock. */
        receive(selection,types[1],1);
        release_fd(1);
        wl_data_offer_destroy(selection);
        selection=NULL;
    }
}
static void key(void *d,struct wl_keyboard *k,uint32_t serial,uint32_t t,uint32_t code,uint32_t down) {
    if(source && code==30 && down) {
        CHECK(!clipboard);
        clipboard=make_source();
        wl_data_device_set_selection(device,clipboard,serial);
    }
}
static void mods(void *d,struct wl_keyboard *k,uint32_t s,uint32_t x,uint32_t l,uint32_t z,uint32_t g) {}
static void repeat_info(void *d,struct wl_keyboard *k,int32_t rate,int32_t delay) { repeat=rate==0; }
static const struct wl_keyboard_listener keyboard_events={
    .keymap=keymap,.enter=key_enter,.leave=key_leave,.key=key,.modifiers=mods,.repeat_info=repeat_info
};
static void pointer_enter(void *d,struct wl_pointer *p,uint32_t serial,
                          struct wl_surface *s,wl_fixed_t x,wl_fixed_t y) {}
static void pointer_leave(void *d,struct wl_pointer *p,uint32_t serial,struct wl_surface *s) {}
static void pointer_motion(void *d,struct wl_pointer *p,uint32_t t,wl_fixed_t x,wl_fixed_t y) {}
static void button(void *d,struct wl_pointer *p,uint32_t serial,uint32_t t,uint32_t code,uint32_t down) {
    if(!source || !down || !clipboard) return;
    CHECK(!drag);
    drag=make_source();
    wl_data_source_set_actions(drag,COPY|MOVE);
    /* A forged serial may neither consume the real grab nor start a drag. */
    wl_data_device_start_drag(device,drag,surface,NULL,serial+1);
    wl_data_device_start_drag(device,drag,surface,icon,serial);
    wl_surface_attach(icon,sprite,attempt ? 0:23,attempt ? 0:27);
    wl_surface_damage_buffer(icon,0,0,30,24);
    wl_surface_commit(icon);
    klog("P9_DRAG %d\n",++attempt);
}
static const struct wl_pointer_listener pointer_events={
    .enter=pointer_enter,.leave=pointer_leave,.motion=pointer_motion,.button=button
};

int probe_data(struct wl_display *display,struct wl_data_device_manager *m,struct wl_seat *seat,
               struct wl_surface *window,int role,struct wl_compositor *compositor,struct wl_shm *shm) {
    connection=display;
    source=role==1;
    surface=window;
    manager=m;
    device=wl_data_device_manager_get_data_device(manager,seat);
    CHECK(device && !wl_data_device_add_listener(device,&device_events,NULL));
    struct wl_keyboard *keyboard=wl_seat_get_keyboard(seat);
    struct wl_pointer *pointer=wl_seat_get_pointer(seat);
    CHECK(keyboard && !wl_keyboard_add_listener(keyboard,&keyboard_events,NULL));
    CHECK(pointer && !wl_pointer_add_listener(pointer,&pointer_events,NULL));
    CHECK(wl_display_roundtrip(display)>=0 && repeat);
    if(source) {
        int fd=memfd_create("p9-icon",0);
        CHECK(fd>=0 && !ftruncate(fd,PAGE));
        uint32_t *map=mmap(NULL,PAGE,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
        CHECK(map!=MAP_FAILED);
        for(int i=0;i<30*24;i++) map[i]=0xffea35aa;
        CHECK(!munmap(map,PAGE));
        struct wl_shm_pool *pool=wl_shm_create_pool(shm,fd,PAGE);
        close(fd);
        CHECK(pool);
        sprite=wl_shm_pool_create_buffer(pool,0,30,24,120,WL_SHM_FORMAT_ARGB8888);
        wl_shm_pool_destroy(pool);
        icon=wl_compositor_create_surface(compositor);
        CHECK(sprite && icon && wl_display_roundtrip(display)>=0);
    }
    klog("P9_READY %d\n",role);
    for(;;) {
        CHECK(wl_display_roundtrip(display)>=0);
        if(ready(0)) {
            release_fd(0);
            receive(selection,types[2],2);
        }
        if(ready(2)) {
            release_fd(2);
            transferred=1;
            klog("P9_MULTI_MIME_OK\n");
        }
        if(ready(1)) {
            release_fd(1);
            wl_data_offer_finish(hover);
            wl_data_offer_destroy(hover);
            hover=NULL;
            klog("P9_URI_OK %d\n",enters);
        }
        if(source && attempt==4 && !drag) {
            wl_surface_destroy(icon);
            wl_buffer_destroy(sprite);
            wl_data_device_release(device);
            wl_pointer_release(pointer);
            wl_keyboard_release(keyboard);
            wl_data_source_destroy(clipboard);
            CHECK(wl_display_roundtrip(display)>=0);
            klog("P9_RELEASE_OK\n");
            wl_display_disconnect(display);
            return 0;
        }
        usleep(30000);
    }
}
