#include "ewwl.h"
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
       XDG, TOP, POINTER, KEYBOARD, POOL, BUF_A, BUF_B, FRAME };
static const char *const interfaces[] = {
    [COMPOSITOR]="wl_compositor", [SHM]="wl_shm", [WM]="xdg_wm_base",
    [SEAT]="wl_seat", [TEXT]="ew_text_v1"
};
typedef union {
    struct cmsghdr align;
    unsigned char bytes[CMSG_SPACE(sizeof(int))];
} control_t;

struct ewwl {
    int fd, incoming, outgoing, failed, closed;
    unsigned used, queued, offset;
    word input[1024];
    unsigned char output[8192];
    char title[64],app_id[112];
    uint64_t deadline;
    word globals[TEXT+1];
    int bound, xrgb, seat, keymap, focus, mods, x, y;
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

static int queue(ewwl_t *c,word id,unsigned op,const word *a,unsigned n) {
    unsigned bytes=(n+2)*4;
    CHECK(bytes<=sizeof(c->output)-c->queued);
    word header[]={id,(bytes<<16)|op};
    unsigned char *dst=c->output+c->queued;
    memcpy(dst,header,8);
    if(n) memcpy(dst+8,a,n*4);
    c->queued+=bytes;
    return 0;
}

/* A positive short sendmsg transfers the fd exactly once. Never associate
 * it with bytes from earlier messages still waiting for socket space. */
static int flush(ewwl_t *c) {
    if(!c->queued) return 0;
    int n;
    if(c->outgoing>=0 && !c->offset) {
        control_t control={0};
        struct iovec iov={c->output,c->queued};
        struct msghdr msg={.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.bytes,
                           .msg_controllen=sizeof(control.bytes)};
        struct cmsghdr *h=CMSG_FIRSTHDR(&msg);
        CHECK(h);
        h->cmsg_level=SOL_SOCKET;
        h->cmsg_type=SCM_RIGHTS;
        h->cmsg_len=CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(h),&c->outgoing,sizeof(int));
        n=sendmsg(c->fd,&msg,MSG_DONTWAIT);
        if(n>0) { close(c->outgoing); c->outgoing=-1; }
    } else {
        n=send(c->fd,c->output,c->offset ? c->offset:c->queued,MSG_DONTWAIT);
        if(n>0 && c->offset) c->offset-=n;
    }
    if(n<0 && (errno==EAGAIN || errno==EINTR)) return 0;
    CHECK(n>0);
    c->queued-=n;
    memmove(c->output,c->output+n,c->queued);
    return 0;
}

static int receive(ewwl_t *c) {
    control_t control={0};
    struct iovec iov={(char*)c->input+c->used,sizeof(c->input)-c->used};
    struct msghdr msg={.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.bytes,
                       .msg_controllen=sizeof(control.bytes)};
    int n=recvmsg(c->fd,&msg,MSG_DONTWAIT);
    if(n<0 && (errno==EAGAIN || errno==EINTR)) return 0;
    CHECK(n>0);
    struct cmsghdr *h=CMSG_FIRSTHDR(&msg);
    if(h) {
        CHECK(h->cmsg_level==SOL_SOCKET && h->cmsg_type==SCM_RIGHTS &&
              h->cmsg_len==CMSG_LEN(sizeof(int)));
        int fd;
        memcpy(&fd,CMSG_DATA(h),sizeof(fd));
        if(c->incoming>=0) { close(fd); return -1; }
        c->incoming=fd;
    }
    CHECK(!(msg.msg_flags&MSG_CTRUNC));
    c->used+=n;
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
    if(!title || strlen(title)>=64 || w<1 || h<1 || w>2048 || h>2048) return NULL;
    ewwl_t *c=calloc(1,sizeof(*c));
    if(!c) return NULL;
    c->incoming=c->outgoing=-1;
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
    c->deadline=kernel_tic_ms(0)+5000;
    c->fd=socket(AF_UNIX,SOCK_STREAM,0);
    if(c->fd<0 || fcntl(c->fd,F_SETFL,O_NONBLOCK)<0 || connect(c->fd,(const struct sockaddr*)&endpoint,sizeof(endpoint)) || start(c)) {
        ewwl_close(c);
        return NULL;
    }
    return c;
}

void ewwl_close(ewwl_t *c) {
    if(!c) return;
    if(c->fd>=0) close(c->fd);
    if(c->incoming>=0) close(c->incoming);
    if(c->outgoing>=0) close(c->outgoing);
    if(c->pixels) munmap(c->pixels,c->bw*c->bh*4);
    free(c);
}

static int bind_window(ewwl_t *c) {
    CHECK(!c->bound);
    for(unsigned i=COMPOSITOR;i<=TEXT;i++) {
        if(i==TEXT && !c->globals[i]) continue;
        CHECK(c->globals[i]);
        unsigned len=strlen(interfaces[i])+1, n=(len+3)/4;
        word args[16]={c->globals[i],len};
        memcpy(args+2,interfaces[i],len);
        args[n+2]=1;
        args[n+3]=i;
        CHECK(!queue(c,REGISTRY,0,args,n+4));
    }
    c->bound=1;
    SEND(COMPOSITOR,0,SURFACE);
    SEND(WM,2,XDG,SURFACE);
    SEND(XDG,1,TOP);
    CHECK(!string_request(c,TOP,2,c->title));
    if(c->app_id[0]) CHECK(!string_request(c,TOP,3,c->app_id));
    SEND(SURFACE,6);
    return 0;
}

int ewwl_width(const ewwl_t *c) { return c->w; }
int ewwl_height(const ewwl_t *c) { return c->h; }
int ewwl_ready(const ewwl_t *c) {
    return c && !c->failed && !c->closed && c->configured && !c->busy &&
           sizeof(c->output)-c->queued>=768;
}

static int submit(ewwl_t *c,const word *pixels,const ewwl_rect_t *r,unsigned count) {
    unsigned size=c->w*c->h*4;
    if(c->bw!=c->w || c->bh!=c->h) {
        /* Alternate ids across resizes. The old id stays retired until
         * delete_id; the pool is destroyed immediately after create_buffer. */
        CHECK(!c->pool_live && !c->retiring && c->outgoing<0);
        if(c->pixels) {
            SEND(c->buffer,0);
            c->retiring=c->buffer;
            CHECK(!munmap(c->pixels,c->bw*c->bh*4));
            c->pixels=NULL;
        }
        count=0;
        c->buffer=c->buffer==BUF_A ? BUF_B:BUF_A;
        c->outgoing=memfd_create("ewwl",0);
        CHECK(c->outgoing>=0 && !ftruncate(c->outgoing,size));
        void *p=mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED,c->outgoing,0);
        CHECK(p!=MAP_FAILED);
        c->pixels=p;
        c->bw=c->w;
        c->bh=c->h;
        c->offset=c->queued;
        c->pool_live=1;
        SEND(SHM,0,POOL,size);
        SEND(POOL,0,c->buffer,0,c->w,c->h,c->w*4,1);
        SEND(POOL,1);
    }
    SEND(SURFACE,1,c->buffer,0,0);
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
    SEND(SURFACE,3,FRAME);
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

int ewwl_copy(ewwl_t *c,const char *s) {
    CHECK(c && c->focus && c->globals[TEXT] && !c->closed && !c->failed);
    return string_request(c,TEXT,0,s);
}
int ewwl_paste(ewwl_t *c) {
    CHECK(c && c->focus && c->globals[TEXT] && !c->closed && !c->failed);
    SEND(TEXT,1);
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
        CHECK(n==2 && a[0]==1 && a[1]>=11 && a[1]<=65536 && c->incoming>=0);
        char *map=mmap(NULL,a[1],PROT_READ,MAP_SHARED,c->incoming,0);
        CHECK(map!=MAP_FAILED);
        int ok=!memcmp(map,"xkb_keymap",10) && !map[a[1]-1];
        CHECK(!munmap(map,a[1]));
        close(c->incoming);
        c->incoming=-1;
        CHECK(ok);
        c->keymap=1;
    } else if(op==1 || op==2) {
        CHECK(c->keymap && (op==1 ? n>=3 && a[2]==(n-3)*4:n==2) && a[1]==SURFACE);
        c->focus=op==1;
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
        if(e->down) {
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
        for(unsigned i=COMPOSITOR;i<=TEXT;i++)
            if(!c->globals[i] && strlen(interfaces[i])+1==a[1] &&
               !memcmp(a+2,interfaces[i],a[1])) c->globals[i]=a[0];
        break;
    case SYNC:
        CHECK(!op && n==1);
        return bind_window(c);
    case DISPLAY:
        CHECK(op==1 && n==1);
        if(a[0]==FRAME && c->done) c->callback_deleted=1;
        else if(a[0]==POOL && c->pool_live) c->pool_live=0;
        else if(a[0] && a[0]==c->retiring) c->retiring=0;
        else CHECK(a[0]==SYNC);
        break;
    case SHM:
        CHECK(!op && n==1);
        if(a[0]==1) c->xrgb=1;
        break;
    case WM:
        CHECK(!op && n==1);
        SEND(WM,3,a[0]);
        break;
    case SEAT:
        CHECK(!op && n==1 && (a[0]&3)==3);
        if(!c->seat) {
            SEND(SEAT,0,POINTER);
            SEND(SEAT,1,KEYBOARD);
            c->seat=1;
        }
        break;
    case KEYBOARD:
        return keyboard(c,e,op,a,n);
    case POINTER:
        if(!op || op==2) {
            CHECK(op==2 ? n==3:n==4 && a[1]==SURFACE);
            c->x=(int)a[n-2]/256;
            c->y=(int)a[n-1]/256;
            e->type=EWWL_MOTION;
        } else if(op==1) {
            CHECK(n==2 && a[1]==SURFACE);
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
    case TEXT:
        CHECK(op<=2 && n>=2 && a[0] && a[0]<=sizeof(e->text) &&
              (a[0]+3)/4==n-1 && !((const char*)(a+1))[a[0]-1]);
        memcpy(e->text,a+1,a[0]);
        CHECK(strlen(e->text)==a[0]-1);
        e->type=op==0 ? EWWL_PASTE:op==1 ? EWWL_TEXT:EWWL_PREEDIT;
        break;
    case TOP:
        if(op==1 && !n) {
            e->type=EWWL_CLOSE;
            c->closed=1;
            break;
        }
        CHECK(!op && n>=3 && a[2]==(n-3)*4 && a[0]<=2048 && a[1]<=2048);
        c->next_w=a[0] ? (int)a[0]:c->w;
        c->next_h=a[1] ? (int)a[1]:c->h;
        c->have_size=1;
        break;
    case XDG:
        CHECK(!op && n==1 && c->have_size && c->xrgb);
        SEND(XDG,4,a[0]);
        if(!c->configured || c->next_w!=c->w || c->next_h!=c->h)
            e->type=EWWL_RESIZE;
        else SEND(SURFACE,6);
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

static int pump(ewwl_t *c,ewwl_event_t *e) {
    CHECK(!flush(c));
    if(c->printable) {
        e->type=EWWL_TEXT;
        e->text[0]=c->printable;
        e->code=c->printable_code;
        c->printable=0;
        return 1;
    }
    /* Bound work even if the peer continuously sends internal events. */
    for(unsigned i=0;i<32;i++) {
        unsigned bytes=c->used>=8 ? c->input[1]>>16:8;
        CHECK(bytes>=8 && bytes<=sizeof(c->input) && !(bytes%4));
        if(c->used<bytes) {
            int n=receive(c);
            CHECK(n>=0);
            if(!n) break;
            continue;
        }
        CHECK(!dispatch(c,e,c->input[0],c->input[1]&65535,c->input+2,bytes/4-2));
        c->used-=bytes;
        memmove(c->input,(char*)c->input+bytes,c->used);
        if(c->busy && c->released && c->callback_deleted && !c->retiring && !c->pool_live) {
            c->busy=0;
            e->type=EWWL_FRAME;
        }
        if(e->type) break;
    }
    CHECK(!flush(c));
    return e->type!=0;
}

int ewwl_poll(ewwl_t *c,ewwl_event_t *e) {
    CHECK(c && e && !c->failed);
    if(c->closed) return 0;
    memset(e,0,sizeof(*e));
    int rc=pump(c,e);
    if(rc<0 || (!rc && (!c->configured || c->busy) && kernel_tic_ms(0)>=c->deadline)) {
        c->failed=1;
        return -1;
    }
    e->mods=c->mods;
    e->focus=c->focus;
    e->w=c->w;
    e->h=c->h;
    if(e->type!=EWWL_AXIS) { e->x=c->x; e->y=c->y; }
    return rc;
}

int ewwl_wait(ewwl_t *const *windows,unsigned count,int timeout) {
    struct pollfd fds[32];
    if(!windows || !count || count>32 || timeout<0) return -1;
    for(unsigned i=0;i<count;i++) {
        ewwl_t *c=windows[i];
        if(!c || c->failed || c->closed) return -1;
        if(c->printable || (c->used>=8 && c->used>=c->input[1]>>16)) return 1;
        fds[i]=(struct pollfd){.fd=c->fd,.events=POLLIN|(c->queued ? POLLOUT:0)};
    }
    return poll(fds,count,timeout);
}
