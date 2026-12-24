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
    int type,state,pressed,x,y,button,bottom,n,zh,tab,hover;
    word *pixels;
    grect_t area,drag,marks[16];
    char msg[100];
    uint64_t next,start;
    unsigned frames,total,peak,bytes;
} shot;

#define SH_TEXT(en,cn) (shot.zh ? (cn):(en))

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
    const char *lang=getenv("NSH_LANG");
    if(!lang) lang=getenv("LANG");
    shot.zh=lang && !strncmp(lang,"zh",2);
    shot.type=mode;
    shot.state=SH_WAIT;
    redraw=1;
}

static void shot_done(const char *msg) {
    free(shot.pixels);
    shot.pixels=NULL;
    shot.state=SH_DONE;
    shot.pressed=shot.tab=shot.button=shot.hover=0;
    shot.drag=(grect_t){0};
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
    snprintf(shot.msg,sizeof(shot.msg),SH_TEXT("Saved ~/Shots%s","已保存 ~/Shots%s"),path+n);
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
        shot_done(SH_TEXT("Save failed. Check ~/Shots and free space.","保存失败，请检查 ~/Shots 和可用空间"));
    }
    services_notify(SH_TEXT("Screenshot","截图"),shot.msg);
    redraw=1;
}

static void shot_ready(grect_t a) {
    shot.area=a;
    shot.state=SH_EDIT;
    shot.bottom=a.y<dp(84) && a.h<desktop_h/2;
    shot.tab=shot.hover=0;
    klog("P18_EDIT mode=%d x=%d y=%d w=%d h=%d\n",shot.type,a.x,a.y,a.w,a.h);
}

static void shot_freeze(graph_t *g) {
    int w=g->w,h=g->h;
    if(w<1 || h<1 || w>16777216/h ||
       !(shot.pixels=malloc((size_t)w*h*4))) {
        shot_done(SH_TEXT("Capture unavailable. Insufficient memory.","内存不足，无法截图"));
        return;
    }
    if(shot.type==SH_WINDOW) {
        peer_t *p=focus;
        if(!p || !scene_visible(p) || !p->conn->pixels) {
            shot_done(SH_TEXT("Focus a window first.","请先选中窗口"));
            return;
        }
        /* Isolate the focused surface. Transparent pixels see neutral
         * backing, never the windows beneath it. Exclude decorations. */
        for(int i=0;i<w*h;i++) shot.pixels[i]=0xff162435;
        grect_t a=intersection((grect_t){0,0,w,h},
            (grect_t){p->x,p->y,visible_width(p),visible_height(p)});
        if(!a.w || !a.h) { shot_done(SH_TEXT("Window outside desktop.","窗口位于屏幕外")); return; }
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
            strcpy(shot.msg,shot.type==SH_REGION ? SH_TEXT("Drag a region","拖动选区"):
                shot.type==SH_PICK ? SH_TEXT("Tap a pixel","轻点取色"):SH_TEXT("Drag / 2 fps test (no file)","拖动测试 2 fps（不写文件）"));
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
    if(!bytes) { shot_done(SH_TEXT("Encode failed","编码失败")); return; }
    shot.total+=us;
    if(us>shot.peak) shot.peak=us;
    shot.bytes+=bytes;
    shot.frames++;
    shot.next=kernel_tic_ms(0)+500;
    if(shot.frames>=6) {
        unsigned avg=shot.total/shot.frames;
        klog("P18_PROBE w=%d h=%d frames=%u elapsed_ms=%u avg_us=%u peak_us=%u bytes=%u\n",
             a.w,a.h,shot.frames,(unsigned)(kernel_tic_ms(0)-shot.start),avg,shot.peak,shot.bytes);
        snprintf(shot.msg,sizeof(shot.msg),SH_TEXT("6 PNGs / %u us avg / %u KB","6 张 PNG / 平均 %u us / %u KB"),avg,shot.bytes/1024);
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
    int id=SH_CLOSE-(b.x+b.w-1-x)/dp(58);
    return id<SH_FLIP ? -1:id; /* Keep the caption out of the image hit area. */
}

static int shot_enabled(int id) {
    if(id==SH_FLIP || id==SH_CLOSE) return 1;
    return shot.state==SH_EDIT && (id==SH_SAVE || (id==SH_UNDO && shot.n));
}

static void shot_activate(int id) {
    if(!shot_enabled(id)) return;
    if(id==SH_CLOSE) capture_cancel();
    else if(id==SH_FLIP) { shot.bottom=!shot.bottom; shot.hover=0; }
    else if(id==SH_SAVE) shot_save();
    else if(id==SH_UNDO) {
        shot.n--;
        if(!shot.n && shot.tab==SH_UNDO) shot.tab=SH_FLIP;
    }
    redraw=1;
}

void capture_key(int code) {
    if(code==1) { capture_cancel(); return; }
    if(shot.pressed || shot.state==SH_WAIT) return;
    if(code==28 || code==96 || (code==57 && shot.tab))
        shot_activate(shot.tab ? shot.tab:shot.state==SH_DONE ? SH_CLOSE:SH_SAVE);
    else if(code==14) shot_activate(SH_UNDO);
    else if(code==15 || code==105 || code==106) {
        do {
            if(code==105) shot.tab=shot.tab<=SH_FLIP ? SH_CLOSE:shot.tab-1;
            else shot.tab=shot.tab==SH_CLOSE ? SH_FLIP:shot.tab+1;
        } while(!shot_enabled(shot.tab));
        redraw=1;
    }
}

void capture_pointer(int x,int y,int down) {
    if(!capture_active() || shot.state==SH_WAIT || lock_active()) return;
    x=clamp(x,0,desktop_w-1); y=clamp(y,0,desktop_h-1);
    int hit=shot_button(x,y);
    if(hit!=shot.hover) { shot.hover=hit; redraw=1; }
    if(down>0) {
        shot.pressed=1;
        shot.x=x; shot.y=y;
        if(shot.tab || hit) redraw=1;
        shot.tab=0;
        shot.button=hit;
        return;
    }
    if(!shot.pressed) return;
    if(down<0) shot.pressed=0;
    if(shot.button) {
        if(down<0) {
            redraw=1;
            if(shot.button==hit) shot_activate(hit);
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
            snprintf(shot.msg,sizeof(shot.msg),SH_TEXT("Copied %s  (%d, %d)","已复制 %s  (%d, %d)"),hex,x,y);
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
            strcpy(shot.msg,SH_TEXT("Testing PNG / 2 fps","测试 PNG / 2 fps"));
        } else shot_ready(a);
        shot.drag=(grect_t){0};
    }
    redraw=1;
}

static void capture_paint(graph_t *g,grect_t r) {
    int full=r.w==desktop_w && r.h==desktop_h;
    if(shot.state==SH_WAIT && full) shot_freeze(g);
    if(shot.state==SH_RUN && full && kernel_tic_ms(0)>=shot.next) shot_measure(g);
    grect_t area=shot.state==SH_EDIT ? shot.area:shot.drag;
    if(shot.pixels) for(int y=r.y;y<r.y+r.h;y++) {
        int i=y*g->w+r.x;
        memcpy(g->buffer+i,shot.pixels+i,r.w*4);
        /* Dim only the preview. Never modify the source used by PNG or pick. */
        if(area.w>0 && area.h>0) {
            int inside=y>=area.y && y<area.y+area.h;
            int end=r.x+r.w;
            for(int x=r.x;x<end;x++) {
                if(inside && x>=area.x && x<area.x+area.w) {
                    x=area.x+area.w-1;
                    continue;
                }
                word *px=g->buffer+y*g->w+x;
                *px=0xff000000|((*px&0xfefefe)>>1);
            }
        }
    }
    const ew_theme_t *t=theme_current();
    if(shot.state==SH_EDIT) {
        shot_box(g,shot.area,t->focus);
        for(int i=0;i<shot.n;i++) shot_box(g,shot.marks[i],0xffff4141);
    }
    if(shot.drag.w) shot_box(g,shot.drag,0xffffac39);
    grect_t b=shot_bar();
    int radius=dp(t->radius);
    graph_fill_round(g,b.x,b.y,b.w,b.h,radius,t->border);
    graph_fill_round(g,b.x+1,b.y+1,b.w-2,b.h-2,radius,t->surface);
    int room=ui_logical(b.w-4*dp(58))-22;
    int left=ui_logical(b.x)+12,top=ui_logical(b.y);
    if(room>20) {
        if(shot.state==SH_EDIT || (shot.state==SH_SELECT && area.w)) {
            char info[72];
            snprintf(info,sizeof(info),SH_TEXT("%d × %d px    Marks %d/16","%d × %d 像素    标注 %d/16"),
                     area.w,area.h,shot.n);
            shell_heading(g,left,top+4,room,info,15,t->ink);
            const char *hint=shot.state==SH_SELECT ? SH_TEXT("Release to select","松开确定选区"):
                shot.n==16 ? SH_TEXT("Limit reached · Undo a mark","标注已满，请先撤销"):
                SH_TEXT("Drag to mark  ·  Enter to save  ·  Esc to exit","拖动标注  ·  回车保存  ·  Esc 退出");
            shell_body(g,left,top+29,room,hint,13,t->muted);
        } else shell_heading(g,left,top+17,room,shot.msg,15,t->ink);
    }
    const char *labels[]={"",SH_TEXT("Move","移位"),SH_TEXT("Undo","撤销"),
                          SH_TEXT("Save","保存"),SH_TEXT("Exit","退出")};
    for(int i=SH_FLIP;i<=SH_CLOSE;i++) {
        int x=b.x+b.w-(SH_CLOSE+1-i)*dp(58);
        int on=shot_enabled(i),pressed=shot.pressed && shot.button==i && shot.hover==i;
        int primary=on && (i==SH_SAVE || (shot.state==SH_DONE && i==SH_CLOSE));
        word edge=!on ? t->surface:shot.tab==i ? t->focus:shot.hover==i ? t->muted:t->border;
        word bg=!on ? t->surface:pressed ? t->ink:primary ? t->accent:t->bg;
        word ink=!on ? t->muted:pressed ? t->bg:primary ? t->on_accent:t->ink;
        graph_fill_round(g,x+dp(2),b.y+dp(4),dp(54),dp(48),radius,edge);
        graph_fill_round(g,x+dp(4),b.y+dp(6),dp(50),dp(44),radius,bg);
        shell_button(g,ui_logical(x)+4,top+17,50,labels[i],dpi_font()>110 ? 12:14,ink);
    }
}
#undef SH_TEXT
