/* Included in scene.c so the snapshot is taken after composition, before
 * cursor and capture chrome. No raw pixel access from the desktop socket. */
#include "capture-png.h"
#include "prefs.h"
#include "productivity.h"
#include "services.h"
#include "native.h"
#ifdef EWWAYD_LEGACY
#define native_sleeping() 0
#endif

enum { SH_FULL=1, SH_REGION, SH_WINDOW, SH_PICK, SH_PROBE };
enum { SH_WAIT=1, SH_SELECT, SH_EDIT, SH_RUN, SH_DONE };
static struct {
    int type,state,pressed,x,y,button,bottom,n;
    word *pixels;
    grect_t area,drag,marks[16];
    char msg[100];
    uint64_t next,start;
    unsigned frames,total,peak,bytes;
} shot;

int capture_active(void) { return shot.state!=0; }

void capture_cancel(void) {
    if(!capture_active()) return;
    free(shot.pixels);
    memset(&shot,0,sizeof(shot));
    redraw=1;
}

void capture_begin(int mode) {
    if(!native_mode || lock_active() || native_sleeping() || capture_active() ||
       mode<SH_FULL || mode>SH_PROBE || drag_active()) return;
    shot.type=mode;
    shot.state=SH_WAIT;
    redraw=1;
}

static void shot_done(const char *msg) {
    free(shot.pixels);
    shot.pixels=NULL;
    shot.state=SH_DONE;
    shot.pressed=0;
    if(msg) snprintf(shot.msg,sizeof(shot.msg),"%s",msg);
}

static int shot_store(const word *src,grect_t area) {
    session_info_t user;
    char path[144];
    struct stat st;
    if(!prefs_home(&user)) return 0;
    int n=snprintf(path,sizeof(path),"%s/Shots",user.home);
    if(n<1 || n>(int)sizeof(path)-32 ||
       (lstat(path,&st) && mkdir(path,0700)) ||
       lstat(path,&st) || !S_ISDIR(st.st_mode) || st.st_uid!=getuid()) return 0;
    static unsigned index;
    int fd=-1;
    for(int i=0;i<64;i++) {
        snprintf(path+n,32,"/shot-%u-%u.png",(unsigned)kernel_tic_ms(0),++index);
        if(!lstat(path,&st)) continue;
        fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_NONBLOCK,0600);
        break;
    }
    if(fd<0) return 0;
    unsigned bytes=shot_png(fd,src,desktop_w,area.w,area.h);
    if(close(fd) || !bytes || lstat(path,&st) || !S_ISREG(st.st_mode) ||
       st.st_uid!=getuid() || st.st_size!=bytes) {
        unlink(path);
        return 0;
    }
    snprintf(shot.msg,sizeof(shot.msg),"Saved ~/Shots%s",path+n);
    klog("P18_PNG name=%s bytes=%u marks=%d\n",path+n+1,bytes,shot.n);
    return 1;
}

static void shot_box(graph_t *g,grect_t a,word color) {
    for(int i=0;i<dp(3) && 2*i<a.w && 2*i<a.h;i++)
        graph_rect(g,a.x+i,a.y+i,a.w-2*i,a.h-2*i,color);
}

static void shot_save(void) {
    if(shot.state!=SH_EDIT || lock_active() || native_sleeping()) return;
    graph_t dest;
    graph_init(&dest,shot.pixels,desktop_w,desktop_h);
    for(int i=0;i<shot.n;i++) shot_box(&dest,shot.marks[i],0xffff4141);
    grect_t a=shot.area;
    if(shot_store(shot.pixels+a.y*desktop_w+a.x,a)) shot_done(NULL);
    else {
        klog("P18_SAVE_FAILED\n");
        shot_done("Save failed. Check ~/Shots and free space.");
    }
    services_notify("Screenshot",shot.msg);
    redraw=1;
}

static void shot_ready(grect_t a) {
    shot.area=a;
    shot.state=SH_EDIT;
    shot.bottom=a.y<dp(84) && a.h<desktop_h/2;
    snprintf(shot.msg,sizeof(shot.msg),"%d x %d  /  Drag to mark",a.w,a.h);
    klog("P18_EDIT mode=%d x=%d y=%d w=%d h=%d\n",shot.type,a.x,a.y,a.w,a.h);
}

static void shot_freeze(graph_t *g) {
    int w=g->w,h=g->h;
    if(w<1 || h<1 || w>16777216/h ||
       !(shot.pixels=malloc((size_t)w*h*4))) {
        shot_done("Capture unavailable. Insufficient memory.");
        return;
    }
    if(shot.type==SH_WINDOW) {
        peer_t *p=focus;
        if(!p || !scene_visible(p) || !p->conn->pixels) {
            shot_done("Focus a window first.");
            return;
        }
        /* Isolate the focused surface. Transparent pixels see neutral
         * backing, never the windows beneath it. Exclude decorations. */
        for(int i=0;i<w*h;i++) shot.pixels[i]=0xff162435;
        grect_t a=intersection((grect_t){0,0,w,h},
            (grect_t){p->x,p->y,visible_width(p),visible_height(p)});
        if(!a.w || !a.h) { shot_done("Window outside desktop."); return; }
        for(int y=a.y;y<a.y+a.h;y++) {
            word *dst=shot.pixels+y*w+a.x;
            const word *src=p->conn->pixels+(y-p->y)*p->w+(a.x-p->x);
            if(p->conn->opaque) memcpy(dst,src,a.w*4);
            else blend_row(dst,src,a.w);
        }
        shot_ready(a);
    } else {
        memcpy(shot.pixels,g->buffer,(size_t)w*h*4);
        if(shot.type==SH_FULL) shot_ready((grect_t){0,0,w,h});
        else {
            shot.state=SH_SELECT;
            strcpy(shot.msg,shot.type==SH_REGION ? "Drag a region":
                shot.type==SH_PICK ? "Tap a pixel":"Drag / 2 fps test (no file)");
            klog("P18_SELECT mode=%d\n",shot.type);
        }
    }
}

static uint64_t shot_us(void) {
    uint64_t t;
    return kernel_tic_nsec(&t) ? kernel_tic_ms(0)*1000:t/1000;
}

void capture_tick(void) {
    if(!capture_active()) return;
    if(lock_active() || native_sleeping()) { capture_cancel(); return; }
    if(shot.state==SH_RUN && kernel_tic_ms(0)>=shot.next) redraw=1;
}

static void shot_measure(graph_t *g) {
    grect_t a=shot.area;
    uint64_t t=shot_us();
    unsigned bytes=shot_png(-1,g->buffer+a.y*g->w+a.x,g->w,a.w,a.h);
    unsigned us=(unsigned)(shot_us()-t);
    if(!bytes) { shot_done("Encode failed"); return; }
    shot.total+=us;
    if(us>shot.peak) shot.peak=us;
    shot.bytes+=bytes;
    shot.frames++;
    shot.next=kernel_tic_ms(0)+500;
    if(shot.frames>=6) {
        unsigned avg=shot.total/shot.frames;
        klog("P18_PROBE w=%d h=%d frames=%u elapsed_ms=%u avg_us=%u peak_us=%u bytes=%u\n",
             a.w,a.h,shot.frames,(unsigned)(kernel_tic_ms(0)-shot.start),avg,shot.peak,shot.bytes);
        snprintf(shot.msg,sizeof(shot.msg),"6 PNGs / %u us avg / %u KB",avg,shot.bytes/1024);
        shot_done(NULL);
    }
}

enum { SH_FLIP=1,SH_UNDO,SH_SAVE,SH_CLOSE };
static grect_t shot_bar(void) {
    int w=clamp(dp(648),0,desktop_w);
    return (grect_t){(desktop_w-w)/2,shot.bottom ? desktop_h-dp(56):0,w,dp(56)};
}

static int shot_button(int x,int y) {
    grect_t b=shot_bar();
    if(y<b.y || y>=b.y+b.h || x<b.x || x>=b.x+b.w) return 0;
    return SH_CLOSE-(b.x+b.w-1-x)/dp(58);
}

void capture_key(int code) {
    if(code==1 || (shot.state==SH_DONE && code==28)) capture_cancel();
    else if(code==28) shot_save();
    else if(code==14 && shot.n) { shot.n--; redraw=1; }
}

void capture_pointer(int x,int y,int down) {
    if(!capture_active() || shot.state==SH_WAIT || lock_active()) return;
    x=clamp(x,0,desktop_w-1); y=clamp(y,0,desktop_h-1);
    if(down>0) {
        shot.pressed=1;
        shot.x=x; shot.y=y;
        shot.button=shot_button(x,y);
        if(shot.button<1) shot.button=0;
        return;
    }
    if(!shot.pressed) return;
    if(down<0) shot.pressed=0;
    if(shot.button) {
        if(down<0 && shot.button==shot_button(x,y)) {
            if(shot.button==SH_CLOSE) capture_cancel();
            else if(shot.button==SH_FLIP) shot.bottom=!shot.bottom;
            else if(shot.state==SH_EDIT && shot.button==SH_SAVE) shot_save();
            else if(shot.state==SH_EDIT && shot.n) shot.n--;
            redraw=1;
        }
        return;
    }
    if(shot.state!=SH_SELECT && shot.state!=SH_EDIT) return;
    if(shot.state==SH_SELECT && shot.type==SH_PICK) {
        if(down<0) {
            unsigned color=shot.pixels[y*desktop_w+x];
            char hex[8];
            snprintf(hex,sizeof(hex),"#%02X%02X%02X",(color>>16)&255,(color>>8)&255,color&255);
            clip_put(&text_store,hex,EW_APP_palette);
            snprintf(shot.msg,sizeof(shot.msg),"Copied %s  (%d, %d)",hex,x,y);
            klog("P18_PICK x=%d y=%d\n",x,y);
            shot_done(NULL);
            redraw=1;
        }
        return;
    }
    grect_t a={x<shot.x ? x:shot.x,y<shot.y ? y:shot.y,abs(x-shot.x)+1,abs(y-shot.y)+1};
    if(shot.state==SH_EDIT) a=intersection(a,shot.area);
    if(shot.type==SH_PROBE) {
        if(a.w>320) a.w=320;
        if(a.h>180) a.h=180;
    }
    shot.drag=a;
    if(down<0) {
        if(shot.state==SH_EDIT) {
            if(a.w>1 && a.h>1 && shot.n<16) shot.marks[shot.n++]=a;
        } else if(shot.type==SH_PROBE) {
            free(shot.pixels); shot.pixels=NULL;
            shot.state=SH_RUN;
            shot.area=a;
            shot.start=kernel_tic_ms(0);
            strcpy(shot.msg,"Testing PNG / 2 fps");
        } else shot_ready(a);
        shot.drag=(grect_t){0};
    }
    redraw=1;
}

static void capture_paint(graph_t *g,grect_t r) {
    int full=r.w==desktop_w && r.h==desktop_h;
    if(shot.state==SH_WAIT && full) shot_freeze(g);
    if(shot.state==SH_RUN && full && kernel_tic_ms(0)>=shot.next) shot_measure(g);
    if(shot.pixels) for(int y=r.y;y<r.y+r.h;y++) {
        int i=y*g->w+r.x;
        memcpy(g->buffer+i,shot.pixels+i,r.w*4);
    }
    if(shot.state==SH_EDIT) {
        shot_box(g,shot.area,0xff48daff);
        for(int i=0;i<shot.n;i++) shot_box(g,shot.marks[i],0xffff4141);
    }
    if(shot.drag.w) shot_box(g,shot.drag,0xffffac39);
    const ew_theme_t *t=theme_current();
    grect_t b=shot_bar();
    graph_fill_rect(g,b.x,b.y,b.w,b.h,t->surface);
    const char *labels[]={"","Move","Undo","Save","Exit"};
    int room=b.w-dp(232);
    if(room>dp(40))
        shell_heading(g,ui_logical(b.x)+5,ui_logical(b.y)+17,ui_logical(room)-10,shot.msg,15,t->ink);
    for(int i=1;i<=4;i++) {
        int x=b.x+b.w-(5-i)*dp(58),on=(i==1 || i==4 || shot.state==SH_EDIT);
        graph_fill_round(g,x+dp(2),b.y+dp(4),dp(54),dp(48),dp(8),on ? t->accent:t->bg);
        shell_heading(g,ui_logical(x)+7,ui_logical(b.y)+17,46,labels[i],14,on ? t->on_accent:t->muted);
    }
}
