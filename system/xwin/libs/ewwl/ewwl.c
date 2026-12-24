#include "ewwl.h"
#include "../../apps/ewwayd/desktop-api.h"
#include "../../apps/ewwayd/settings-api.h"
#define THEME_NONCE EW_MOTION_WATCH
#include <sys/un.h>
#include <sys/mman.h>
#include <errno.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>
#include <ewoksys/proc.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef uint32_t word;
enum { DISPLAY=1, REGISTRY, SYNC, COMPOSITOR, SHM, WM, SEAT, TEXT, SURFACE,
       XDG, TOP, POINTER, KEYBOARD, POOL, BUF_A, BUF_B, FRAME, WINDOW, INPUT, GESTURE, TOUCH, STRIDE=32, WINDOWS=12 };
static const char *const interfaces[] = {
    [COMPOSITOR]="wl_compositor", [SHM]="wl_shm", [WM]="xdg_wm_base",
    [SEAT]="wl_seat", [TEXT]="ew_text_v1", [WINDOW]="ew_window_v1",
    [INPUT]="ew_input_v1", [GESTURE]="ew_gesture_v1"
};
typedef union {
    struct cmsghdr align;
    unsigned char bytes[CMSG_SPACE(sizeof(int))];
} control_t;

/* Globals share one socket and one FD queue. Each toplevel owns a disjoint
 * block of IDs. Never reuse a block: late releases/deletes cannot target a
 * replacement window, even when the local array slot is reused. */
typedef struct {
    int fd, incoming, outgoing, failed;
    unsigned used, queued, offset;
    word input[1024];
    unsigned char output[8192];
    int want_touch,want_theme;
    word pref_nonce;
    int pref_wait,pref_result;
    pref_state_t *pref_out;
    struct { word surface; int id,x,y; } touches[10];
    word globals[GESTURE+1], next, pointer, keyboard;
    int bound, xrgb, seat, keymap;
    ewwl_t *windows[WINDOWS];
} display_t;

typedef struct event_node {
    struct event_node *next;
    ewwl_event_t event;
} event_node_t;

struct ewwl {
    display_t *d;
    word base,token;
    int input_enabled,touch_frame,confirm_close;
    event_node_t *head,*tail;
    unsigned pending;
    int closed,failed,focus,mods,x,y;
    int mode,next_mode,minimized;
    char title[64],app_id[112];
    uint64_t deadline;
    char printable;
    int printable_code;
    int w,h,next_w,next_h,configured,have_size;
    int busy, released, done, callback_deleted, pool_live;
    word buffer, retiring;
    int bw,bh;
    void *pixels;
};

#define CHECK(x) do { if(!(x)) return -1; } while(0)
#define SEND(id,op,...) do { const word args_[]={0, __VA_ARGS__}; \
    CHECK(!queue(c,id,op,args_+1,sizeof(args_)/4-1)); } while(0)

static int local(word id) {
    return (id>=SURFACE && id<=TOP) || (id>=POOL && id<=FRAME);
}

static word object(const ewwl_t *c,word id) {
    return id + (local(id) ? c->base:0);
}

static int valid_size(unsigned w,unsigned h) {
    return w && h && w<=4096 && h<=4096 && w*h<=4*1024*1024;
}

static int queue(ewwl_t *c,word id,unsigned op,const word *a,unsigned n) {
    unsigned bytes=(n+2)*4;
    CHECK(bytes<=sizeof(c->d->output)-c->d->queued);
    word header[]={object(c,id),(bytes<<16)|op};
    unsigned char *dst=c->d->output+c->d->queued;
    memcpy(dst,header,8);
    if(n) memcpy(dst+8,a,n*4);
    c->d->queued+=bytes;
    return 0;
}

/* A positive short sendmsg transfers the fd exactly once. Never associate
 * it with bytes from earlier messages still waiting for socket space. */
static int flush(ewwl_t *c) {
    if(!c->d->queued) return 0;
    int n;
    if(c->d->outgoing>=0 && !c->d->offset) {
        control_t control={0};
        struct iovec iov={c->d->output,c->d->queued};
        struct msghdr msg={.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.bytes,
                           .msg_controllen=sizeof(control.bytes)};
        struct cmsghdr *h=CMSG_FIRSTHDR(&msg);
        CHECK(h);
        h->cmsg_level=SOL_SOCKET;
        h->cmsg_type=SCM_RIGHTS;
        h->cmsg_len=CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(h),&c->d->outgoing,sizeof(int));
        n=sendmsg(c->d->fd,&msg,MSG_DONTWAIT);
        if(n>0) { close(c->d->outgoing); c->d->outgoing=-1; }
    } else {
        n=send(c->d->fd,c->d->output,c->d->offset ? c->d->offset:c->d->queued,MSG_DONTWAIT);
        if(n>0 && c->d->offset) c->d->offset-=n;
    }
    if(n<0 && (errno==EAGAIN || errno==EINTR)) return 0;
    CHECK(n>0);
    c->d->queued-=n;
    memmove(c->d->output,c->d->output+n,c->d->queued);
    return 0;
}

static int receive(ewwl_t *c) {
    control_t control={0};
    struct iovec iov={(char*)c->d->input+c->d->used,sizeof(c->d->input)-c->d->used};
    struct msghdr msg={.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.bytes,
                       .msg_controllen=sizeof(control.bytes)};
    int n=recvmsg(c->d->fd,&msg,MSG_DONTWAIT);
    if(n<0 && (errno==EAGAIN || errno==EINTR)) return 0;
    CHECK(n>0);
    struct cmsghdr *h=CMSG_FIRSTHDR(&msg);
    if(h) {
        CHECK(h->cmsg_level==SOL_SOCKET && h->cmsg_type==SCM_RIGHTS &&
              h->cmsg_len==CMSG_LEN(sizeof(int)));
        int fd;
        memcpy(&fd,CMSG_DATA(h),sizeof(fd));
        if(c->d->incoming>=0) { close(fd); return -1; }
        c->d->incoming=fd;
    }
    CHECK(!(msg.msg_flags&MSG_CTRUNC));
    c->d->used+=n;
    return 1;
}

static int string_request(ewwl_t *c,word id,unsigned op,const char *text) {
    word args[513]={0};
    CHECK(text && strlen(text)<2048);
    args[0]=strlen(text)+1;
    memcpy(args+1,text,args[0]);
    return queue(c,id,op,args,1+(args[0]+3)/4);
}

static int start(ewwl_t *c) {
    SEND(DISPLAY,1,REGISTRY);
    SEND(DISPLAY,0,SYNC);
    return flush(c);
}

ewwl_t *ewwl_open(const char *title,int w,int h) {
    return ewwl_open_app(title,w,h,getenv("EW_APP_ID"),getenv("EW_START_TOKEN"));
}

ewwl_t *ewwl_open_app(const char *title,int w,int h,const char *app_id,const char *token) {
    static const struct sockaddr_un endpoint={.sun_family=AF_UNIX,.sun_path="/tmp/wayland-0"};
    if(!title || strlen(title)>=64 || !valid_size(w,h)) return NULL;
    ewwl_t *c=calloc(1,sizeof(*c));
    if(!c) return NULL;

    c->w=w;
    c->h=h;
    strcpy(c->title,title);
    if(app_id && *app_id) {
        if(strlen(app_id)>63 || strchr(app_id,'@')) { free(c); return NULL; }
        if(!token || !*token) token="0";
        if(strlen(token)>10 || strspn(token,"0123456789")!=strlen(token)) { free(c); return NULL; }
        int pid=getpid();
        snprintf(c->app_id,sizeof(c->app_id),"%s@%s:%d:%u",app_id,token,pid,proc_get_uuid(pid));
    }
    c->d=calloc(1,sizeof(*c->d));
    if(!c->d) { free(c); return NULL; }
    c->d->windows[0]=c;
    c->d->next=STRIDE;
    c->d->incoming=c->d->outgoing=-1;
    c->deadline=kernel_tic_ms(0)+5000;
    c->d->fd=socket(AF_UNIX,SOCK_STREAM,0);
    if(c->d->fd<0 || fcntl(c->d->fd,F_SETFL,O_NONBLOCK)<0 || connect(c->d->fd,(const struct sockaddr*)&endpoint,sizeof(endpoint)) || start(c)) {
        ewwl_close(c);
        return NULL;
    }
    return c;
}

static int destroy_objects(ewwl_t *c) {
    if(c->buffer) SEND(c->buffer,0);
    SEND(TOP,0);
    SEND(XDG,0);
    SEND(SURFACE,0);
    return flush(c);
}

void ewwl_close(ewwl_t *c) {
    if(!c) return;
    display_t *d=c->d;
    unsigned remaining=0;
    for(unsigned k=0;k<10;k++)
        if(d->touches[k].surface==object(c,SURFACE)) d->touches[k].surface=0;
    for(unsigned i=0;i<WINDOWS;i++) {
        if(d->windows[i]==c) d->windows[i]=NULL;
        if(d->windows[i]) remaining++;
    }
    if(!remaining) {
        if(d->fd>=0) close(d->fd);
        if(d->incoming>=0) close(d->incoming);
        if(d->outgoing>=0) close(d->outgoing);
        free(d);
    } else if(!d->failed && destroy_objects(c)) d->failed=1;
    while(c->head) {
        event_node_t *next=c->head->next;
        free(c->head);
        c->head=next;
    }
    if(c->pixels) munmap(c->pixels,c->bw*c->bh*4);
    free(c);
}

static int map_window(ewwl_t *c,ewwl_t *parent,int modal) {
    SEND(COMPOSITOR,0,object(c,SURFACE));
    SEND(WM,2,object(c,XDG),object(c,SURFACE));
    SEND(XDG,1,object(c,TOP));
    CHECK(!string_request(c,TOP,2,c->title));
    if(c->app_id[0]) CHECK(!string_request(c,TOP,3,c->app_id));
    if(parent) {
        SEND(TOP,1,object(parent,TOP));
        if(modal) SEND(WINDOW,0,object(c,TOP),1);
    }
    SEND(SURFACE,6);
    return 0;
}

ewwl_t *ewwl_open_child(ewwl_t *parent,const char *title,int w,int h,int modal) {
    if(!parent || !parent->configured || parent->closed || parent->failed ||
       !title || strlen(title)>=64 || !valid_size(w,h)) return NULL;
    display_t *d=parent->d;
    if(d->failed || !d->globals[WINDOW] || d->next>=0xff000000 ||
       sizeof(d->output)-d->queued<512) return NULL;
    unsigned slot=0;
    while(slot<WINDOWS && d->windows[slot]) slot++;
    if(slot==WINDOWS) return NULL;
    ewwl_t *c=calloc(1,sizeof(*c));
    if(!c) return NULL;
    c->d=d;
    c->base=d->next;
    d->next+=STRIDE;
    c->w=w;
    c->h=h;
    strcpy(c->title,title);
    c->deadline=kernel_tic_ms(0)+5000;
    d->windows[slot]=c;
    if(map_window(c,parent,modal)) { d->failed=1; ewwl_close(c); return NULL; }
    return c;
}

static int live(ewwl_t *c) {
    return c && c->configured && !c->closed && !c->failed && !c->d->failed;
}

int ewwl_activate(ewwl_t *c) {
    CHECK(live(c) && c->d->globals[WINDOW]);
    SEND(WINDOW,1,object(c,TOP));
    return 0;
}

int ewwl_title(ewwl_t *c,const char *title) {
    CHECK(live(c) && title && strlen(title)<sizeof(c->title));
    CHECK(!string_request(c,TOP,2,title));
    strcpy(c->title,title);
    return 0;
}

int ewwl_mode(const ewwl_t *c) {
    return c->minimized ? EWWL_MINIMIZED:c->mode;
}

int ewwl_set_mode(ewwl_t *c,int mode) {
    CHECK(live(c) && mode>=EWWL_NORMAL && mode<=EWWL_MINIMIZED);
    if(mode==EWWL_MINIMIZED) { SEND(TOP,13); return 0; }
    if(c->minimized) CHECK(!ewwl_activate(c));
    if(c->mode==EWWL_FULLSCREEN && mode!=EWWL_FULLSCREEN) SEND(TOP,12);
    if(mode==EWWL_MAXIMIZED) SEND(TOP,9);
    else if(mode==EWWL_FULLSCREEN) SEND(TOP,11,0);
    else SEND(TOP,10);
    return 0;
}

static int bind_window(ewwl_t *c) {
    CHECK(!c->d->bound);
    for(unsigned i=COMPOSITOR;i<=GESTURE;i++) {
        if(!interfaces[i] || ((i>=TEXT) && !c->d->globals[i])) continue;
        if(i==GESTURE && !c->d->want_touch) continue;
        CHECK(c->d->globals[i]);
        unsigned len=strlen(interfaces[i])+1, n=(len+3)/4;
        word args[16]={c->d->globals[i],len};
        memcpy(args+2,interfaces[i],len);
        args[n+2]=1;
        args[n+3]=i;
        CHECK(!queue(c,REGISTRY,0,args,n+4));
    }
    if(c->d->want_theme && c->d->globals[TEXT])
        SEND(TEXT,DESK_CONTROL,THEME_NONCE,DESK_THEME_WATCH,0);
    c->d->bound=1;
    return map_window(c,NULL,0);
}

int ewwl_width(const ewwl_t *c) { return c->w; }
int ewwl_height(const ewwl_t *c) { return c->h; }
int ewwl_ready(const ewwl_t *c) {
    return c && !c->failed && !c->d->failed && !c->closed && c->configured && !c->busy &&
           (c->d->outgoing<0 || (c->bw==c->w && c->bh==c->h)) &&
           sizeof(c->d->output)-c->d->queued>=768;
}

static int submit(ewwl_t *c,const word *pixels,const ewwl_rect_t *r,unsigned count) {
    unsigned size=c->w*c->h*4;
    if(c->bw!=c->w || c->bh!=c->h) {
        /* Alternate ids across resizes. The old id stays retired until
         * delete_id; the pool is destroyed immediately after create_buffer. */
        CHECK(!c->pool_live && !c->retiring && c->d->outgoing<0);
        if(c->pixels) {
            SEND(c->buffer,0);
            c->retiring=c->buffer;
            CHECK(!munmap(c->pixels,c->bw*c->bh*4));
            c->pixels=NULL;
        }
        count=0;
        c->buffer=c->buffer==BUF_A ? BUF_B:BUF_A;
        c->d->outgoing=memfd_create("ewwl",0);
        CHECK(c->d->outgoing>=0 && !ftruncate(c->d->outgoing,size));
        void *p=mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED,c->d->outgoing,0);
        CHECK(p!=MAP_FAILED);
        c->pixels=p;
        c->bw=c->w;
        c->bh=c->h;
        c->d->offset=c->d->queued;
        c->pool_live=1;
        SEND(SHM,0,object(c,POOL),size);
        SEND(POOL,0,object(c,c->buffer),0,c->w,c->h,c->w*4,1);
        SEND(POOL,1);
    }
    SEND(SURFACE,1,object(c,c->buffer),0,0);
    unsigned copied=0;
#ifdef EW_P5_FULL
    count=0;
#endif
    if(r && count<=EWWL_MAX_DAMAGE) for(unsigned i=0;i<count;i++) {
        int x=r[i].x<0 ? 0:r[i].x,y=r[i].y<0 ? 0:r[i].y;
        int64_t right=(int64_t)r[i].x+r[i].w,bottom=(int64_t)r[i].y+r[i].h;
        if(right>c->w) right=c->w;
        if(bottom>c->h) bottom=c->h;
        if(x>=right || y>=bottom) continue;
        for(int row=y;row<bottom;row++) {
            unsigned pos=row*c->w+x;
            memcpy((word*)c->pixels+pos,pixels+pos,(right-x)*4);
        }
        SEND(SURFACE,2,x,y,right-x,bottom-y);
        copied+=(right-x)*(bottom-y);
    }
    if(!copied) {
        memcpy(c->pixels,pixels,size);
        SEND(SURFACE,2,0,0,c->w,c->h);
        copied=size/4;
    }
#ifdef EW_P5_TRACE
    klog("P5_COPY pid=%d pixels=%u rects=%u\n",getpid(),copied,count);
#endif
    SEND(SURFACE,3,object(c,FRAME));
    SEND(SURFACE,6);
    c->busy=1;
    c->deadline=kernel_tic_ms(0)+5000;
    c->released=c->done=c->callback_deleted=0;
    return flush(c);
}

int ewwl_present(ewwl_t *c,const word *pixels) {
    return ewwl_present_damage(c,pixels,NULL,0);
}

int ewwl_present_damage(ewwl_t *c,const word *pixels,const ewwl_rect_t *r,unsigned count) {
    if(!c || !pixels || c->closed || c->failed) return -1;
    if(!ewwl_ready(c)) return 1;
    if(submit(c,pixels,r,count)) { c->failed=1; return -1; }
    return 0;
}

int ewwl_enable_theme(ewwl_t *c) {
    CHECK(c && !c->d->bound);
    c->d->want_theme=1;
    return 0;
}

int ewwl_enable_touch(ewwl_t *c) {
    CHECK(c && !c->d->bound);
    c->d->want_touch=1;
    return 0;
}

int ewwl_set_input(ewwl_t *c,word token) {
    CHECK(live(c));
    if(!c->d->globals[INPUT]) return 0;
    CHECK(!token || c->focus);
    if(c->token!=token) SEND(INPUT,0,object(c,SURFACE),token);
    c->input_enabled=1;
    c->token=token;
    return 1;
}

void ewwl_confirm_close(ewwl_t *c,int enable) {
    if(c) c->confirm_close=!!enable;
}

int ewwl_settings(ewwl_t *c,int kind,int value) {
    CHECK(c && c->focus && c->d->globals[TEXT] && live(c));
    if(kind==-1) { SEND(TEXT,4); }
    else {
        CHECK(kind>=0 && kind<=2 && value>=0 && value<=(kind ? 100:1));
        SEND(TEXT,5,kind,value);
    }
    return 0;
}

int ewwl_copy(ewwl_t *c,const char *s) {
    CHECK(c && c->focus && c->d->globals[TEXT] && !c->closed && !c->failed);
    return string_request(c,TEXT,0,s);
}
int ewwl_paste(ewwl_t *c) {
    CHECK(c && c->focus && c->d->globals[TEXT] && !c->closed && !c->failed);
    if(c->token) SEND(INPUT,1,object(c,SURFACE),c->token);
    else SEND(TEXT,1);
    return 0;
}

/* P3 exports a single US layout. Shell IME-consumed keys never arrive here. */
int ewwl_printable(int code,int mods) {
    static const char plain[]="1234567890-=qwertyuiop[]asdfghjkl;'`\\zxcvbnm,./ ";
    static const char upper[]="!@#$%^&*()_+QWERTYUIOP{}ASDFGHJKL:\"~|ZXCVBNM<>? ";
    static const unsigned char codes[]={
        2,3,4,5,6,7,8,9,10,11,12,13,16,17,18,19,20,21,22,23,24,25,26,27,
        30,31,32,33,34,35,36,37,38,39,40,41,43,44,45,46,47,48,49,50,51,52,53,57
    };
    if(mods&(EWWL_CTRL|EWWL_ALT|EWWL_SUPER)) return 0;
    for(unsigned i=0;i<sizeof(codes);i++) if(codes[i]==code) {
        int shift=!!(mods&EWWL_SHIFT);
        if(plain[i]>='a' && plain[i]<='z' && (mods&EWWL_CAPS)) shift=!shift;
        return shift ? upper[i]:plain[i];
    }
    return 0;
}

static int keyboard(ewwl_t *c,ewwl_event_t *e,unsigned op,const word *a,unsigned n) {
    if(!op) {
        CHECK(n==2 && a[0]==1 && a[1]>=11 && a[1]<=65536 && c->d->incoming>=0);
        char *map=mmap(NULL,a[1],PROT_READ,MAP_SHARED,c->d->incoming,0);
        CHECK(map!=MAP_FAILED);
        int ok=!memcmp(map,"xkb_keymap",10) && !map[a[1]-1];
        CHECK(!munmap(map,a[1]));
        close(c->d->incoming);
        c->d->incoming=-1;
        CHECK(ok);
        c->d->keymap=1;
    } else if(op==1 || op==2) {
        CHECK(c->d->keymap && (op==1 ? n>=3 && a[2]==(n-3)*4:n==2) && a[1]==object(c,SURFACE));
        c->focus=op==1;
        if(!c->focus) c->token=0;
        c->mods=0;
        e->type=EWWL_FOCUS;
    } else if(op==4) {
        CHECK(n==5);
        word mask=a[1]|a[2];
        c->mods=(mask&1 ? EWWL_SHIFT:0)|(mask&4 ? EWWL_CTRL:0)|
                (mask&8 ? EWWL_ALT:0)|(a[3]&2 ? EWWL_CAPS:0)|(mask&64 ? EWWL_SUPER:0);
    } else {
        CHECK(op==3 && n==4 && c->focus && a[3]<=1);
        e->type=EWWL_KEY;
        e->code=a[2];
        e->down=a[3];
        if(e->down && !c->input_enabled) {
            c->printable=ewwl_printable(a[2],c->mods);
            c->printable_code=e->code;
        }
    }
    return 0;
}

static int dispatch(ewwl_t *c,ewwl_event_t *e,word id,unsigned op,const word *a,unsigned n) {
    switch(id) {
    case REGISTRY:
        CHECK(!op && n>=4 && a[1] && a[1]<=4*(n-3) && (a[1]+3)/4==n-3 &&
              !((const char*)(a+2))[a[1]-1] && a[n-1]>=1);
        for(unsigned i=COMPOSITOR;i<=GESTURE;i++)
            if(interfaces[i] && !c->d->globals[i] && strlen(interfaces[i])+1==a[1] &&
               !memcmp(a+2,interfaces[i],a[1])) c->d->globals[i]=a[0];
        break;
    case SYNC:
        CHECK(!op && n==1);
        return bind_window(c);
    case DISPLAY:
        CHECK(op==1 && n==1);
        if(a[0]==object(c,FRAME) && c->done) c->callback_deleted=1;
        else if(a[0]==object(c,POOL) && c->pool_live) c->pool_live=0;
        else if(a[0] && a[0]==object(c,c->retiring)) c->retiring=0;
        else CHECK(a[0]==SYNC);
        break;
    case SHM:
        CHECK(!op && n==1);
        if(a[0]==1) c->d->xrgb=1;
        break;
    case WM:
        CHECK(!op && n==1);
        SEND(WM,3,a[0]);
        break;
    case SEAT:
        CHECK(!op && n==1 && (a[0]&3)==3);
        if(!c->d->seat) {
            SEND(SEAT,0,POINTER);
            SEND(SEAT,1,KEYBOARD);
            if(c->d->want_touch && (a[0]&4)) SEND(SEAT,2,TOUCH);
            c->d->seat=1;
        }
        break;
    case KEYBOARD:
        return keyboard(c,e,op,a,n);
    case POINTER:
        if(!op || op==2) {
            CHECK(op==2 ? n==3:n==4 && a[1]==object(c,SURFACE));
            c->x=(int)a[n-2]/256;
            c->y=(int)a[n-1]/256;
            e->type=EWWL_MOTION;
        } else if(op==1) {
            CHECK(n==2 && a[1]==object(c,SURFACE));
            e->type=EWWL_LEAVE;
        } else if(op==3) {
            CHECK(n==4 && a[3]<=1);
            e->type=EWWL_BUTTON;
            e->code=a[2];
            e->down=a[3];
        } else {
            CHECK(op==4 && n==3 && a[1]<=1);
            e->type=EWWL_AXIS;
            if(a[1]) e->x=(int)a[2]/256;
            else e->y=(int)a[2]/256;
        }
        break;
    case GESTURE:
        CHECK(!op && n==7 && a[0]==object(c,SURFACE) && a[2]>=1 && a[2]<=3);
        e->time_ms=a[1];
        e->type=EWWL_LONG_PRESS+a[2]-1;
        e->x=(int)a[3]/256;
        e->y=(int)a[4]/256;
        e->dx_fixed=(int)a[5];
        e->dy_fixed=(int)a[6];
        break;
    case INPUT:
        CHECK(op<=3 && n>=3 && a[0]==object(c,SURFACE));
        if(!c->focus || !c->token || a[1]!=c->token) break;
        e->token=a[1];
        if(op==3) {
            CHECK(n==3 && (a[2]==14 || a[2]==28));
            e->type=EWWL_SOFT_KEY;
            e->code=a[2];
            break;
        }
        CHECK(n>=4 && a[2] && a[2]<=sizeof(e->text) && (a[2]+3)/4==n-3 &&
              !((const char*)(a+3))[a[2]-1]);
        memcpy(e->text,a+3,a[2]);
        CHECK(strlen(e->text)==a[2]-1);
        e->type=op==0 ? EWWL_TEXT:op==1 ? EWWL_PREEDIT:EWWL_PASTE;
        break;
    case TEXT:
        if(op==5) {
            CHECK(n==4);
            e->type=EWWL_SETTINGS;
            e->dark=a[0]; e->volume=a[1]; e->brightness=a[2]; e->brightness_control=a[3];
            break;
        }
        CHECK(op<=2 && n>=2 && a[0] && a[0]<=sizeof(e->text) &&
              (a[0]+3)/4==n-1 && !((const char*)(a+1))[a[0]-1]);
        memcpy(e->text,a+1,a[0]);
        CHECK(strlen(e->text)==a[0]-1);
        e->type=op==0 ? EWWL_PASTE:op==1 ? EWWL_TEXT:EWWL_PREEDIT;
        break;
    case WINDOW:
        CHECK(!op && n==2 && a[0]==object(c,TOP) && a[1]<=1);
        c->minimized=a[1];
        e->type=EWWL_STATE;
        break;
    case TOP:
        if(op==1 && !n) {
            e->type=EWWL_CLOSE;
            if(!c->confirm_close) c->closed=1;
            break;
        }
        CHECK(!op && n>=3 && a[2]==(n-3)*4 && a[0]<=4096 && a[1]<=4096);
        c->next_w=a[0] ? (int)a[0]:c->w;
        c->next_h=a[1] ? (int)a[1]:c->h;
        CHECK(valid_size(c->next_w,c->next_h));
        c->next_mode=EWWL_NORMAL;
        for(unsigned i=3;i<n;i++) {
            if(a[i]==2) c->next_mode=EWWL_FULLSCREEN;
            else if(a[i]==1 && !c->next_mode) c->next_mode=EWWL_MAXIMIZED;
        }
        c->have_size=1;
        break;
    case XDG:
        CHECK(!op && n==1 && c->have_size && c->d->xrgb);
        SEND(XDG,4,a[0]);
        if(!c->configured || c->next_w!=c->w || c->next_h!=c->h)
            e->type=EWWL_RESIZE;
        else {
            if(c->mode!=c->next_mode) e->type=EWWL_STATE;
            SEND(SURFACE,6);
        }
        c->mode=c->next_mode;
        c->w=c->next_w;
        c->h=c->next_h;
        c->configured=1;
        c->have_size=0;
        break;
    case FRAME:
        CHECK(!op && n==1 && c->busy && !c->done);
        c->done=1;
        break;
    case BUF_A: case BUF_B:
        CHECK(!op && !n && c->busy && id==c->buffer && !c->released);
        c->released=1;
        break;
    default: return -1;
    }
    return 0;
}

static void describe_event(const ewwl_t *c,ewwl_event_t *e) {
    e->mods=c->mods;
    e->focus=c->focus;
    e->w=c->w;
    e->h=c->h;
    if(e->type!=EWWL_AXIS && e->type<EWWL_TOUCH_DOWN) { e->x=c->x; e->y=c->y; }
}

/* Each window has its own event queue. An unresponsive sibling may lose
 * its window, but it cannot grow this queue without bound. */
static int post(ewwl_t *c,ewwl_event_t *e) {
    if(!e->type) return 0;
    describe_event(c,e);
    if(e->type==EWWL_MOTION && c->tail && c->tail->event.type==EWWL_MOTION) {
        c->tail->event=*e;
        return 0;
    }
    event_node_t *node=c->pending<128 ? malloc(sizeof(*node)):NULL;
    if(!node) { c->failed=1; return 0; }
    node->next=NULL;
    node->event=*e;
    if(c->tail) c->tail->next=node;
    else c->head=node;
    c->tail=node;
    c->pending++;
    return 0;
}

/* wl_touch.motion/up carry only the contact ID. Keep ownership fixed
 * until up, cancel, or destruction of the original surface. */
static int touch(display_t *d,unsigned op,const word *a,unsigned n) {
    ewwl_event_t e={0};
    if(op==3 || op==4) {
        CHECK(!n);
        for(unsigned i=0;i<WINDOWS;i++) {
            ewwl_t *c=d->windows[i];
            if(!c || c->closed || c->failed) continue;
            if(op==4) {
                for(unsigned k=0;k<10;k++) if(d->touches[k].surface==object(c,SURFACE)) {
                    e.type=EWWL_TOUCH_CANCEL;
                    e.touch_id=d->touches[k].id;
                    post(c,&e);
                }
            } else if(c->touch_frame) {
                e.type=EWWL_TOUCH_FRAME;
                post(c,&e);
            }
            c->touch_frame=0;
        }
        if(op==4) memset(d->touches,0,sizeof(d->touches));
        return 0;
    }
    CHECK((op==0 && n==6) || (op==1 && n==3) || (op==2 && n==4));
    e.touch_id=(int)a[op==0 ? 3:op==1 ? 2:1];
    e.time_ms=a[op==2 ? 0:1];
    unsigned k=0;
    while(k<10 && !(d->touches[k].surface && d->touches[k].id==e.touch_id)) k++;
    if(!op) {
        if(k==10) for(k=0;k<10 && d->touches[k].surface;k++) {}
        CHECK(k<10);
        d->touches[k].id=e.touch_id;
        d->touches[k].surface=a[2];
    }
    if(k>=10) return 0;
    word surface=d->touches[k].surface;
    if(op!=1) {
        d->touches[k].x=(int)a[n-2]/256;
        d->touches[k].y=(int)a[n-1]/256;
    } else d->touches[k].surface=0;
    e.x=d->touches[k].x;
    e.y=d->touches[k].y;
    e.type=!op ? EWWL_TOUCH_DOWN:op==1 ? EWWL_TOUCH_UP:EWWL_TOUCH_MOTION;
    for(unsigned i=0;i<WINDOWS;i++) {
        ewwl_t *c=d->windows[i];
        if(!c || c->closed || c->failed || object(c,SURFACE)!=surface) continue;
        c->touch_frame=1;
        return post(c,&e);
    }
    return 0;
}

static int route(ewwl_t *reader,word id,unsigned op,const word *a,unsigned n) {
    display_t *d=reader->d;
    word target=id;
    if(id==DISPLAY && op==1 && n==1) target=a[0];
    if(id==TOUCH) return touch(d,op,a,n);
    if((id==WINDOW || id==INPUT || id==GESTURE) && n>=1) target=a[0];
    if(id==KEYBOARD && op) {
        if((op==1 || op==2) && n>=2) d->keyboard=a[1];
        target=d->keyboard;
        if(op==2) d->keyboard=0;
    }
    if(id==POINTER) {
        if(op<=1 && n>=2) d->pointer=a[1];
        target=d->pointer;
        if(op==1) d->pointer=0;
    }
    if(id==TEXT && op==DESK_PREFS) {
        CHECK(n>=2);
        if(!d->pref_wait || a[0]!=d->pref_nonce) return 0;
        CHECK(n==2+(a[1] && d->pref_out ? sizeof(pref_state_t)/4:0));
        if(a[1] && d->pref_out) memcpy(d->pref_out,a+2,sizeof(pref_state_t));
        d->pref_result=a[1]==1;
        d->pref_wait=0;
        return 0;
    }
    if(id==TEXT && op==DESK_DOCUMENT) {
        ewwl_event_t e={.type=EWWL_DOCUMENT};
        CHECK(n>=2 && a[0]>=2 && a[0]<=sizeof(e.text) && (a[0]+3)/4==n-1);
        memcpy(e.text,a+1,a[0]);
        CHECK(e.text[0]=='/' && !e.text[a[0]-1] && strlen(e.text)==a[0]-1);
        ewwl_t *root=d->windows[0];
        return root && !root->base && !root->closed ? post(root,&e):0;
    }
    if(id==TEXT && op==DESK_STATE && d->want_theme) {
        ewwl_event_t e={.type=EWWL_THEME};
        _Static_assert(sizeof(ew_theme_t)<=sizeof(e.text),"theme event too large");
        CHECK(n==1+sizeof(ew_theme_t)/4 && a[0]==THEME_NONCE);
        ew_theme_t palette;
        memcpy(&palette,a+1,sizeof(palette));
        e.code=!!(palette.shadow&EW_MOTION_FLAG);
        palette.shadow&=~EW_MOTION_FLAG;
        memcpy(e.text,&palette,sizeof(palette));
        ewwl_t *root=d->windows[0];
        return root && !root->base && !root->closed ? post(root,&e):0;
    }
    if(id==TEXT) target=d->keyboard;
    if(!target) return 0;
    ewwl_t *c=reader;
    if(local(target%STRIDE)) {
        word base=target-target%STRIDE;
        CHECK(base<d->next);
        c=NULL;
        for(unsigned i=0;i<WINDOWS;i++) {
            if(d->windows[i] && d->windows[i]->base==base) {
                c=d->windows[i];
                break;
            }
        }
        /* A close can race with events already queued on the socket. */
        if(!c || c->failed || c->closed) return 0;
        if(id>=STRIDE) id-=base;
    }
    ewwl_event_t e={0};
    CHECK(!dispatch(c,&e,id,op,a,n));
    if(c->busy && c->released && c->callback_deleted && !c->retiring && !c->pool_live) {
        c->busy=0;
        e.type=EWWL_FRAME;
    }
    post(c,&e);
    if(c->printable) {
        e=(ewwl_event_t){.type=EWWL_TEXT,.code=c->printable_code};
        e.text[0]=c->printable;
        c->printable=0;
        post(c,&e);
    }
    return 0;
}

static int pump(ewwl_t *c) {
    display_t *d=c->d;
    CHECK(!flush(c));
    for(unsigned i=0;i<32 && (!c->head || d->pref_wait);i++) {
        unsigned bytes=d->used>=8 ? d->input[1]>>16:8;
        CHECK(bytes>=8 && bytes<=sizeof(d->input) && !(bytes%4));
        if(d->used<bytes) {
            int n=receive(c);
            CHECK(n>=0);
            if(!n) break;
            continue;
        }
        CHECK(!route(c,d->input[0],d->input[1]&65535,d->input+2,bytes/4-2));
        d->used-=bytes;
        memmove(d->input,(char*)d->input+bytes,d->used);
    }
    return flush(c);
}

int ewwl_preferences(ewwl_t *c,unsigned action,unsigned value,const char *binding,void *out,unsigned size) {
    if(!c || c->base || !c->focus || !live(c) || !c->d->globals[TEXT] ||
       c->d->pref_wait || (binding && strlen(binding)>=CHORD_MAX)) return 0;
    if(action==PREF_GET ? !out || size!=sizeof(pref_state_t):out || size) return 0;
    display_t *d=c->d;
    if(!++d->pref_nonce) d->pref_nonce++;
    pref_request_t r={d->pref_nonce,action,value,{0}};
    if(binding) strcpy(r.binding,binding);
    if(queue(c,TEXT,DESK_PREFS,(const word*)&r,sizeof(r)/4)) return 0;
    d->pref_out=out;
    d->pref_wait=1;
    d->pref_result=0;
    uint64_t deadline=kernel_tic_ms(0)+500;
    do {
        if(pump(c)<0) { d->failed=1; break; }
        if(!d->pref_wait) break;
        usleep(1000);
    } while(kernel_tic_ms(0)<deadline);
    d->pref_out=NULL;
    d->pref_wait=0;
    return d->pref_result;
}

int ewwl_poll(ewwl_t *c,ewwl_event_t *e) {
    CHECK(c && e && !c->failed);
    memset(e,0,sizeof(*e));
    if(!c->head && c->closed) return 0;
    if(!c->head && !c->d->failed && pump(c)<0) c->d->failed=1;
    if(c->head) {
        event_node_t *node=c->head;
        *e=node->event;
        c->head=node->next;
        if(!c->head) c->tail=NULL;
        c->pending--;
        free(node);
        return 1;
    }
    if(c->d->failed || c->failed ||
       ((!c->configured || c->busy) && kernel_tic_ms(0)>=c->deadline)) {
        c->failed=1;
        return -1;
    }
    return 0;
}

int ewwl_wait(ewwl_t *const *windows,unsigned count,int timeout) {
    struct pollfd fds[32];
    if(!windows || !count || count>32 || timeout<0) return -1;
    unsigned used=0;
    for(unsigned i=0;i<count;i++) {
        ewwl_t *c=windows[i];
        if(!c) return -1;
        display_t *d=c->d;
        if(c->head || c->failed || c->closed || d->failed ||
           (d->used>=8 && d->used>=d->input[1]>>16)) return 1;
        unsigned j=0;
        while(j<used && fds[j].fd!=d->fd) j++;
        if(j==used) fds[used++]=(struct pollfd){.fd=d->fd,.events=POLLIN|(d->queued ? POLLOUT:0)};
    }
    return poll(fds,used,timeout);
}
