/* All coordinates are terminal cells. Compose before serializing so dialogs
 * never need to erase or repaint the panels behind them over a slow PTY. */
#include "btop.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum { WIDTH=320, HEIGHT=160 };
enum { Text, Muted, Track, Cpu, Mem, Net, Proc, Gold, Red, Highlight, Shade };
static const unsigned palette[] = {
    0xdce7f0, 0x90a3b8, 0x435163, 0x58d6cb, 0x81b9ff, 0xbf99ff,
    0x98db86, 0xf5cb76, 0xff808c, 0x25465c, 0x19212c
};
typedef struct { uint16_t ch; unsigned char fg,bg; } cell;
typedef struct { int x,y,w,h; } rect;
static cell screen[HEIGHT][WIDTH];
static int cols, rows;
static const char *const sorts[] = { "cpu", "mem", "pid", "name" };

static int min(int a,int b) { return a<b ? a:b; }
static int max(int a,int b) { return a>b ? a:b; }

static void glyph(int x,int y,int fg,int ch) {
    if (x<0 || x>=cols || y<0 || y>=rows) return;
    screen[y][x].ch=ch;
    screen[y][x].fg=fg;
}

static void fill(rect r,int bg) {
    for (int y=max(0,r.y);y<min(rows,r.y+r.h);++y)
        for (int x=max(0,r.x);x<min(cols,r.x+r.w);++x)
            screen[y][x]=(cell){' ',Text,bg};
}

/* The table and dialogs display untrusted process arguments. Keep control
 * bytes out of the escape stream and single-cell fields aligned. */
static void label(int x,int y,int w,int color,const char *fmt,...) {
    char text[256];
    va_list args;
    va_start(args,fmt);
    vsnprintf(text,sizeof(text),fmt,args);
    va_end(args);
    for (int i=0;i<w && text[i];++i) {
        unsigned char c=text[i];
        glyph(x+i,y,color,c>=32 && c<127 ? c:'?');
    }
}

static rect panel(rect r,int color,const char *title,const char *right) {
    int x=r.x, y=r.y, end=x+r.w-1, bottom=y+r.h-1;
    for (int i=x+1;i<end;i++) {
        glyph(i,y,color,0x2500);
        glyph(i,bottom,color,0x2500);
    }
    for (int i=y+1;i<bottom;i++) {
        glyph(x,i,color,0x2502);
        glyph(end,i,color,0x2502);
    }
    glyph(x,y,color,0x250c);
    glyph(end,y,color,0x2510);
    glyph(x,bottom,color,0x2514);
    glyph(end,bottom,color,0x2518);
    label(x+2,y,r.w-4,color," %s ",title);
    int n=(int)strlen(right);
    if (n && n+(int)strlen(title)+9<=r.w)
        label(end-n-3,y,n+2,Text," %s ",right);
    return (rect){x+2,y+1,r.w-4,r.h-2};
}

static void size_text(char out[16],uint64_t b) {
    const char units[]="BKMGTPE";
    int power=0;
    uint64_t div=1;
    while (power<6 && b/div>=1024) { div*=1024; ++power; }
    unsigned whole=b/div;
    if (power && whole<100)
        snprintf(out,16,"%u.%u%c",whole,(unsigned)((b%div)*10/div),units[power]);
    else snprintf(out,16,"%u%c",whole,units[power]);
}

static void elapsed(char out[24],uint32_t sec) {
    if (sec>=86400)
        snprintf(out,24,"%ud %02u:%02u",sec/86400,sec/3600%24,sec/60%60);
    else snprintf(out,24,"%02u:%02u:%02u",sec/3600,sec/60%60,sec%60);
}

static int ratio(uint64_t n,uint64_t scale) {
    if (!scale) return 0;
    if (n>=scale) return 1000;
    while (scale>UINT64_MAX/1000) { scale>>=1; n>>=1; }
    return (int)(n*1000/scale);
}

static void meter(int x,int y,int w,int fg,int value) {
    int full=(value*w+999)/1000;
    for (int i=0;i<w;++i) {
        int color=i*10>=w*9 ? Red : i*10>=w*7 ? Gold : fg;
        glyph(x+i,y,i<full?color:Track,i<full?0x2588:0x2500);
    }
}

enum { Load, Ram, Rx, Tx, Read, Write, Metrics };
static uint64_t history[Metrics][WIDTH];
static int head, samples;

void bt_record(const bt_sample *s) {
    history[Load][head]=s->cpu;
    history[Ram][head]=ratio(s->used,s->total);
    history[Rx][head]=s->net_ok?s->rx:0;
    history[Tx][head]=s->net_ok?s->tx:0;
    history[Read][head]=s->disk_ok?s->rd:0;
    history[Write][head]=s->disk_ok?s->wr:0;
    head=(head+1)%WIDTH;
    samples=min(WIDTH,samples+1);
}

/* Use real observations only, newest sample on the right. Rates auto-scale
 * over the visible history. CPU and memory have fixed 0..100% scales. */
static void chart(rect r,int metric,int fg) {
    if (r.h<=0 || r.w<=0) return;
    int n=min(samples,r.w);
    uint64_t scale=metric<=Ram?1000:0;
    if (!scale) for (int i=1;i<=n;i++) {
        uint64_t value=history[metric][(head+WIDTH-i)%WIDTH];
        if (value>scale) scale=value;
    }
    for (int i=1;i<=r.w;i++) {
        int x=r.x+r.w-i;
        int y=r.y+r.h-1;
        glyph(x,y,Track,0x2500);
        if (i>n) continue;
        uint64_t v=history[metric][(head+WIDTH-i)%WIDTH];
        int level=(ratio(v,scale)*r.h*8+999)/1000;
        if (v && !level) level=1;
        for (;level>0;level-=8)
            glyph(x,y--,fg,0x2580+min(level,8));
    }
}

static void cpu_panel(rect outer,const bt_sample *s,const bt_view *v) {
    char clock[24],info[72];
    elapsed(clock,s->uptime);
    snprintf(info,sizeof(info),"%d cores   up %s   %dms",s->cores,clock,v->ms);
    rect r=panel(outer,Cpu,"1 cpu",info);
    if (r.h<=0) return;
    int cores=min(s->cores,64);
    int groups=min((cores+r.h-1)/r.h,max(0,(r.w-22)/18));
    int group_w=groups?min(32,(r.w-22)/groups):0;
    int w=r.w-groups*group_w;
    label(r.x,r.y,w,Cpu,"CPU %3u.%u%%",s->cpu/10,s->cpu%10);
    meter(r.x+12,r.y,w-14,Cpu,min(1000,(int)s->cpu));
    if (w>=45 && r.h>=4) {
        label(r.x,r.y+1,w-2,Muted,"Usage history");
        chart((rect){r.x,r.y+2,w-2,r.h-2},Load,Cpu);
    } else chart((rect){r.x,r.y+1,w-2,r.h-1},Load,Cpu);
    for (int i=0;i<min(cores,groups*r.h);++i) {
        int x=r.x+w+i/r.h*group_w,y=r.y+i%r.h;
        uint32_t pct=s->core[i];
        glyph(x,y,Track,0x2502);
        label(x+2,y,3,Muted,"C%d",i);
        meter(x+6,y,group_w-13,Cpu,min(1000,(int)pct));
        label(x+group_w-6,y,6,Text,"%3u.%u%%",pct/10,pct%10);
    }
}

static void memory_panel(rect outer,const bt_sample *s) {
    char used[16],total[16],free_mem[16],shared[16],rd[16],wr[16],pct[24];
    int load=ratio(s->used,s->total);
    snprintf(pct,sizeof(pct),"%d.%d%%",load/10,load%10);
    rect r=panel(outer,Mem,"2 mem",pct);
    int x=r.x,y=r.y,w=r.w;
    size_text(used,s->used);
    size_text(total,s->total);
    size_text(free_mem,s->total>=s->used?s->total-s->used:0);
    size_text(shared,s->shared);
    label(x,y,w,Text,"RAM %s / %s",used,total);
    if (r.h>=2) meter(x,y+1,w,Mem,load);
    if (r.h>=3) {
        label(x,y+2,w,Muted,"Free %s",free_mem);
        if (w>=23) label(x+w/2,y+2,w-w/2,Muted,"Shm %s",shared);
    }
    if (r.h>=6) chart((rect){x,y+3,w,r.h-5},Ram,Mem);
    if (r.h<4) return;
    int line=y+r.h-1;
    if (!s->disk_ok) {
        label(x,line,w,Muted,samples<2?"Disk measuring...":"Disk I/O   n/a");
        return;
    }
    size_text(rd,s->rd);
    size_text(wr,s->wr);
    if (r.h==4 || w<20) {
        label(x,line,w,Mem,"R %s/s W %s/s",rd,wr);
    } else {
        label(x,line-1,16,Mem,"Read  %s/s",rd);
        label(x,line,16,Mem,"Write %s/s",wr);
        chart((rect){x+16,line-1,w-16,1},Read,Mem);
        chart((rect){x+16,line,w-16,1},Write,Mem);
    }
}

static void net_panel(rect outer,const bt_sample *s) {
    rect r=panel(outer,Net,"3 net",s->net_ok?"B/s":samples<2?"":"n/a");
    if (!s->net_ok) {
        label(r.x,r.y,r.w,Muted,samples<2?"Measuring...":"No network data");
        return;
    }
    char rx[16],tx[16];
    size_text(rx,s->rx);
    size_text(tx,s->tx);
    if (r.h==1) {
        label(r.x,r.y,r.w,Text,"RX %s/s TX %s/s",rx,tx);
        return;
    }
    int half=r.h/2;
    label(r.x,r.y,r.w,Net,"Down  %s/s",rx);
    label(r.x,r.y+half,r.w,Cpu,"Up    %s/s",tx);
    chart((rect){r.x,r.y+1,r.w,half-1},Rx,Net);
    chart((rect){r.x,r.y+half+1,r.w,r.h-half-1},Tx,Cpu);
}

static const bt_proc *row_proc(const bt_sample *s,const bt_view *v,int row) {
    if (row<0 || row>=v->shown || !v->order) return NULL;
    int i=v->order[row];
    return i>=0 && i<s->count ? &s->procs[i]:NULL;
}

static void process_panel(rect outer,const bt_sample *s,bt_view *v) {
    char title[100],sort[36];
    snprintf(title,sizeof(title),"4 proc%s%s",v->tree?" tree":"",v->paused?" PAUSED":"");
    snprintf(sort,sizeof(sort),"< %s%s >",sorts[v->sort],v->reverse?" rev":"");
    rect r=panel(outer,Proc,title,sort);
    int x=r.x,y=r.y,w=r.w;
    int cpu=x+w-7,mem=cpu-8,state=mem-(w>=47?9:0);
    int user=state-(w>=55?11:0),threads=user-(w>=66?5:0);
    int name=x+7,room=threads-name-1;
    int labels=r.h>1;
    if (labels) {
        label(x,y,6,Muted,"   PID");
        label(name,y,room,Muted,"Program");
        if (threads<user) label(threads,y,4,Muted," Thr");
        if (user<state) label(user,y,10,Muted,"User");
        if (state<mem) label(state,y,8,Muted,"State");
        label(mem,y,7,Muted,"    Mem");
        label(cpu,y,7,Muted,"   CPU%%");
        ++y;
    }
    int page=r.h-labels;
    v->offset=max(0,min(v->offset,v->shown-page));
    if (v->selected<v->offset) v->offset=v->selected;
    if (v->selected>=v->offset+page) v->offset=v->selected-page+1;
    if (!v->shown) label(x,y,w,Muted,"No matching processes");
    for (int i=0;i<page;++i) {
        int row=v->offset+i;
        const bt_proc *p=row_proc(s,v,row);
        if (!p) break;
        int active=row==v->selected;
        int line=y+i;
        if (active) fill((rect){x-1,line,w+2,1},Highlight);
        label(x,line,6,active?Proc:Muted,"%6d",p->pid);
        int indent=0;
        if (v->tree && v->depth && v->depth[row]>0 && room>4) {
            indent=min(room-3,2*min(32,v->depth[row]));
            glyph(name+indent-2,line,Muted,0x2514);
            glyph(name+indent-1,line,Muted,0x2500);
        }
        label(name+indent,line,room-indent,active?Proc:Text,"%s",p->name);
        if (threads<user) label(threads,line,4,Muted,"%4d",p->threads);
        if (user<state) label(user,line,10,Muted,"%s",p->user);
        if (state<mem) label(state,line,8,Muted,"%s",p->state);
        char amount[16];
        size_text(amount,p->mem);
        label(mem,line,7,Mem,"%7s",amount);
        label(cpu,line,7,p->cpu>=900?Red:p->cpu?Proc:Muted,"%4u.%u%%",p->cpu/10,p->cpu%10);
    }
    int footer=y+page;
    label(x,footer,w,Text," %d/%d ",v->shown?v->selected+1:0,v->shown);
    if (w>18 && *v->filter) {
        int start=w>=40?13:9;
        label(x+start,footer,w-start,Gold," filter: %s ",v->filter);
    }
}

static void dashboard(const bt_sample *s,bt_view *v) {
    /* Leave room for glyph overhang at the left edge of a Foot pane.
     * Separate adjacent boxes so two borders never blend into one. */
    int height=rows-1,boxes=v->boxes,width=cols-2;
    int cpu_h=0;
    int side=!!(boxes&BT_MEM)+!!(boxes&BT_NET);
    int list=boxes&BT_PROC;
    if (boxes&BT_CPU) {
        cpu_h=side || list ? min(10,max(3,height/3)):height;
        cpu_panel((rect){1,0,width,cpu_h},s,v);
    }
    int h=height-cpu_h;
    int gap=side && list;
    int left=side ? (list ? max(20,width*38/100):width) : 0;
    int mem_h=(boxes&BT_MEM)?(side==1 ? h:(h+1)/2):0;
    if (mem_h) memory_panel((rect){1,cpu_h,left,mem_h},s);
    if (boxes&BT_NET) net_panel((rect){1,cpu_h+mem_h,left,h-mem_h},s);
    if (list) process_panel((rect){1+left+gap,cpu_h,width-left-gap,h},s,v);
    fill((rect){0,height,cols,1},Shade);
    if (v->mode==BT_FILTER) {
        int skip=max(0,(int)strlen(v->filter)-cols+12);
        label(1,height,cols-2,Gold,"Filter: %s_",v->filter+skip);
    } else if (*v->message) {
        label(1,height,cols-2,Gold,"%s",v->message);
    } else {
        label(1,height,9,v->paused?Gold:Cpu,"%s",v->paused?"PAUSED":"btop");
        const char *keys[]={"m menu","h help","q quit","f filter","e tree","u pause",
                            "Enter details","< > sort","+/- interval"};
        int x=9;
        for (unsigned i=0;i<sizeof(keys)/sizeof(keys[0]);++i) {
            int n=(int)strlen(keys[i]);
            if (x+n>=cols) break;
            label(x,height,n,Text,"%s",keys[i]);
            x+=n+3;
        }
    }
}

static void dialog(const bt_sample *s,const bt_view *v) {
    static const char *const help[]={
        "1 2 3 4    Toggle CPU, memory, net, processes",
        "Up / Down  Select process    Home / End  Jump",
        "PgUp / Dn  Change page       Enter  Details",
        "Left/Right Sort column       r  Reverse",
        "f or /     Filter            Del  Clear",
        "Enter      Save filter       Esc  Cancel",
        "e          Tree view         Space  Fold",
        "u          Pause/resume      p  Presets",
        "+ / -      Update interval   t/k  SIGKILL",
        "m          Menu              q  Quit"
    };
    const bt_proc *p=row_proc(s,v,v->selected);
    const char *title=v->mode==BT_HELP?"Key bindings":v->mode==BT_MENU?"btop menu":
                      v->mode==BT_KILL?"Kill process":"Process details";
    int w=min(cols-2,66);
    int h=min(rows-1,v->mode==BT_HELP?12:v->mode==BT_KILL?6:10);
    rect outer={(cols-w)/2,(rows-h)/2,w,h};
    fill(outer,Shade);
    rect r=panel(outer,v->mode==BT_KILL?Red:Cpu,title,v->mode==BT_KILL?"y / n":"Esc  back");
    int x=r.x,y=r.y;
    w=r.w;
    if (v->mode==BT_HELP) {
        for (int i=0;i<r.h;i++) label(x,y+i,w,Text,"%s",help[i]);
    } else if (v->mode==BT_MENU) {
        const char *const panels[]={"CPU","Memory / disks","Network","Processes"};
        for (int i=0;i<4;++i) {
            int on=v->boxes&(1<<i);
            label(x,y+i,w,on?Proc:Muted,"%d   [%c]  %s",i+1,on?'x':' ',panels[i]);
        }
        label(x,y+4,w,Gold,"+/-      Update every %d ms",v->ms);
        label(x,y+5,w,Text,"u        %s",v->paused?"Resume":"Pause");
        label(x,y+6,w,Text,"e        Process tree   %s",v->tree?"on":"off");
        if (r.h>=8) label(x,y+7,w,Text,"h        Key bindings      q   Quit");
    } else if (!p) {
        label(x,y,w,Gold,"Process unavailable");
    } else if (v->mode==BT_KILL) {
        label(x,y,w,Red,"t/k  SIGKILL   PID %d   %s",p->pid,p->name);
        label(x,y+1,w,Text,"%s",p->cmd);
        label(x,y+3,w,Gold,"y  Confirm     any other key  Cancel");
    } else {
        char amount[16],clock[24];
        size_text(amount,p->mem);
        elapsed(clock,p->age);
        label(x,y,w,Proc,"%s   PID %d",p->name,p->pid);
        label(x,y+1,w,Text,"User    %s   UID %d",p->user,p->uid);
        label(x,y+2,w,Text,"Parent  %d   Threads %d   %s",p->ppid,p->threads,p->state);
        label(x,y+3,w,Cpu,"CPU     %u.%u%%   Core %d",p->cpu/10,p->cpu%10,p->core);
        label(x,y+4,w,Mem,"Memory  %s   Age %s",amount,clock);
        label(x,y+5,w,Muted,"Command");
        label(x,y+6,w,Text,"%s",p->cmd);
        if (r.h>=8 && (int)strlen(p->cmd)>w) label(x,y+7,w,Text,"%s",p->cmd+w);
    }
}

typedef struct { char *out; int cap,n; } frame;

static void bytes(frame *f,const char *p,int n) {
    if (f->n<0) return;
    if (n>f->cap-f->n) { f->n=-1; return; }
    memcpy(f->out+f->n,p,n);
    f->n+=n;
}

static void paint(frame *f,int layer,int color) {
    char buf[32];
    unsigned rgb=palette[color];
    int n=snprintf(buf,sizeof(buf),"\033[%d;2;%u;%u;%um",layer,rgb>>16,(rgb>>8)&255,rgb&255);
    bytes(f,buf,n);
}

/* Each frame is independent of the terminal's previous contents. Explicit
 * row positions avoid newline translation and pending-wrap scrolling. */
int bt_draw(char *buf,int cap,const bt_sample *s,bt_view *v) {
    if (!buf || cap<1 || v->cols<1 || v->rows<1) return -1;
    cols=min(v->cols,WIDTH);
    rows=min(v->rows,HEIGHT);
    for (int y=0;y<rows;++y) memset(screen[y],0,cols*sizeof(cell));
    if (cols<54 || rows<10)
        label(0,0,cols,Gold,"btop: resize to at least 54x10");
    else {
        dashboard(s,v);
        if (v->mode>=BT_DETAIL) dialog(s,v);
    }
    frame f={buf,cap,0};
    bytes(&f,"\033[0m",4);
    int fg=-1,bg=0;
    for (int y=0;y<rows && f.n>=0;++y) {
        char pos[24];
        int n=snprintf(pos,sizeof(pos),"\033[%d;1H",y+1);
        bytes(&f,pos,n);
        for (int x=0;x<cols;++x) {
            cell c=screen[y][x];
            if (bg!=c.bg) {
                if (c.bg) paint(&f,48,c.bg);
                else bytes(&f,"\033[49m",5);
                bg=c.bg;
            }
            if (fg!=c.fg && c.ch>32) {
                paint(&f,38,c.fg);
                fg=c.fg;
            }
            if (c.ch<128) {
                char a=c.ch?(char)c.ch:' ';
                bytes(&f,&a,1);
            } else {
                char u[]={0xe0|(c.ch>>12),0x80|((c.ch>>6)&63),0x80|(c.ch&63)};
                bytes(&f,u,3);
            }
        }
    }
    bytes(&f,"\033[0m",4);
    return f.n;
}
