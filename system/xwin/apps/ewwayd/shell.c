#include "state.h"
#include "shell.h"
#include <ewoksys/proc.h>
#include <ewoksys/syscall.h>
#include <ewoksys/vfs.h>
#include <font/font.h>
#include <graph/graph_png.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef EWWAYD_GK_NATIVE
#define P4 "/home/misa/wlp4/"
#define NSH P4 "wlnsh"
#define PALETTE P4 "palette"
#else
#define NSH "/apps/nsh/wlnsh"
#define PALETTE "/apps/palette/palette"
#endif
#define THEME "/usr/x/themes/misawm/"
static const struct {
    const char *title,*icon,*command,*resource;
    int dock;
} apps[]={
    {"Notes","xread",NULL,NULL,-35},
    {"Calculator","calculator",NULL,NULL,35},
    {"NSH","nsh",NSH,"/apps/nsh/res/App.tsx",-105},
    {"Palette","xtheme",PALETTE,NULL,105},
    {"NSH Gallery","ximg",NSH " --gallery","/apps/nsh/res/gallery/App.tsx",0},
    {"Gomoku","xeyes",NSH " --gomoku","/apps/gomoku/res/App.tsx",0},
    {"Activity Monitor","xprocs",NSH " --activity","/apps/activity/res/App.tsx",0}
};
enum { APP_COUNT=sizeof(apps)/sizeof(*apps) };
static int rows[APP_COUNT],row_count,half_width;
static struct { int pid; unsigned uuid; } pending[APP_COUNT];
static graph_t *wall,*icons[APP_COUNT],*logo;
#ifdef EWWAYD_GK_NATIVE
int shell_p4_path;
#endif
static font_t *font,*chinese;
static int menu,pressed,ime,offset;
static char composition[25];
static const char *choices="";
static const struct { const char *key,*value; } table[]={
#include "../xapps/Pinyin.inc"
};
static const struct { const char *key,*value; } phrases[]={
    {"nihao","你好"},{"shijie","世界"},{"zhongwen","中文"},{"shuru","输入"},
    {"shurufa","输入法"},{"ceshi","测试"},{"zhuomian","桌面"},{"biji","笔记"},
    {"zhongguo","中国"},{"nihaoshijie","你好世界"},{"xiexie","谢谢"}
};
static int phrase;
static const char letters[128] = {
    [16]='q','w','e','r','t','y','u','i','o','p',
    [30]='a','s','d','f','g','h','j','k','l',
    [44]='z','x','c','v','b','n','m'
};

static void lookup(void) {
    choices="";
    phrase=offset=0;
    for(unsigned i=0;i<sizeof(phrases)/sizeof(*phrases);i++)
        if(!strcmp(phrases[i].key,composition)) {
            choices=phrases[i].value;
            phrase=1;
            break;
        }
    if(!phrase)
        for(unsigned i=0;i<sizeof(table)/sizeof(*table);i++)
            if(!strcmp(table[i].key,composition)) { choices=table[i].value; break; }
    if(focus && focus->id[EW_TEXT]) text_preedit(focus,composition);
    redraw=1;
}

static graph_t *icon(const char *path,int size) {
    graph_t *src=png_image_new(path);
    if(!src) return NULL;
    graph_t *dst=graph_scale_fitf(src,size,size);
    if(src!=dst) graph_free(src);
    return dst;
}

void shell_init(void) {
    if(!shell_enabled()) return;
    font=font_new("system",true);
    chinese=font_new("system-cn",false);
    logo=icon("/usr/system/icons/ewok.png",26);
    fsinfo_t st;
    int external=native_mode;
#ifdef EWWAYD_GK_NATIVE
    external=external && shell_p4_path;
#endif
    int nsh=external && !vfs_get_by_name(NSH,&st);
    int palette=external && !vfs_get_by_name(PALETTE,&st);
    half_width=80;
    for(int i=0;i<APP_COUNT;i++) {
        if(apps[i].command && (apps[i].resource ?
           !nsh || vfs_get_by_name(apps[i].resource,&st) : !palette)) continue;
        rows[row_count++]=i;
        char path[96];
        if(apps[i].resource) {
            const char *file=strrchr(apps[i].resource,'/');
            snprintf(path,sizeof(path),"%.*s/icon.png",(int)(file-apps[i].resource),apps[i].resource);
            icons[i]=icon(path,44);
        }
        if(!icons[i]) {
            snprintf(path,sizeof(path),THEME "%s/icon.png",apps[i].icon);
            icons[i]=icon(path,44);
        }
        if(i>=2 && apps[i].dock) half_width=150;
    }
    graph_t *src=png_image_new("/usr/x/themes/misawm/xwm/dawn.png");
    if(!src) src=png_image_new("/usr/system/images/wallpapers/wallpaper1.png");
    if(src) {
        wall=graph_new(NULL,desktop_w,desktop_h);
        if(wall) {
            int w=src->w,h=src->h;
            if(w*desktop_h>h*desktop_w) w=h*desktop_w/desktop_h;
            else h=w*desktop_h/desktop_w;
            graph_blt_fit_cpu(src,(src->w-w)/2,(src->h-h)/2,w,h,wall,0,0,desktop_w,desktop_h);
        }
        graph_free(src);
    }
    redraw=1;
    klog("SHELL_READY %dx%d\n",desktop_w,desktop_h);
}

void shell_finish(void) {
    if(wall) graph_free(wall);
    if(logo) graph_free(logo);
    for(int i=0;i<APP_COUNT;i++) if(icons[i]) graph_free(icons[i]);
    if(chinese) font_free(chinese);
    if(font) font_free(font);
}

static peer_t *find_app(int i) {
    for(unsigned j=0;j<CLIENTS;j++)
        if(clients[j].pixels && !strcmp(clients[j].title,apps[i].title))
            return &clients[j].peer;
    return NULL;
}

/* A separately started client can still be compiling its UI before it
 * connects. Check for it on launch or an external map, never on paint. */
static unsigned last_mapped[APP_COUNT];
static unsigned starting_uuid(int app) {
    const char *cmd=apps[app].command;
    int cap=syscall0(SYS_GET_PROCS_NUM);
    if(cap<=0 || cap>16384) return 0;
    cap+=32;
    procinfo_t *ps=malloc(cap*sizeof(*ps));
    if(!ps) return 0;
    int uid=getuid(),gid=getgid();
    unsigned found=0;
    int count=syscall2(SYS_GET_PROCS,cap,(ewokos_addr_t)ps);
    size_t len=strlen(cmd);
    for(int i=0;i<count && i<cap;i++) {
        procinfo_t *p=&ps[i];
        if(p->type!=TASK_TYPE_PROC || p->uuid==last_mapped[app] || p->uid!=uid || p->gid!=gid ||
           p->state==ZOMBIE || p->state==UNUSED || strncmp(p->cmd,cmd,len)) continue;
        size_t end=len;
        while(end<sizeof(p->cmd) && p->cmd[end]==' ') end++;
        if(end<sizeof(p->cmd) && !p->cmd[end]) { found=p->uuid; break; }
    }
    free(ps);
    return found;
}

void shell_window(peer_t *p,int mapped) {
    for(int r=0;r<row_count;r++) {
        int i=rows[r];
        if(strcmp(apps[i].title,p->conn->title)) continue;
        if(mapped) {
            /* The process may outlive its last surface while freeing NSH
             * resources. Don't let that previous instance veto a restart. */
            if(apps[i].command)
                last_mapped[i]=pending[i].pid>0 ? proc_get_uuid(pending[i].pid):starting_uuid(i);
            pending[i].pid=0;
        }
        klog("SHELL_WINDOW %d %d %d %d %u %u\n",i,mapped,p->x,p->y,p->w,p->h);
        break;
    }
}

void native_child_close(void);
void server_child_close(void);
static void launch(int app) {
    menu=0;
    redraw=1;
    peer_t *p=find_app(app);
    if(p) { set_focus(p); return; }
    const char *cmd=apps[app].command;
    if(!cmd) {
        const char *exe="/apps/ewwayd/ewwayd";
#ifdef EWWAYD_GK_NATIVE
        exe=shell_p4_path ? P4 "ewwayd":"/home/misa/wlnative/ewwayd";
#else
        if(gk_mode) exe="/home/misa/wlp3e890/ewwayd";
#endif
        static char builtin[96];
        snprintf(builtin,sizeof(builtin),"%s app %s",exe,app ? "calc":"notes");
        cmd=builtin;
    }
    /* exec changes the process UUID. Check both sides of the exec boundary
     * so double taps during NSH startup do not launch a second instance. */
    int prev=pending[app].pid;
    if(prev>0) {
        procinfo_t info;
        if(proc_check_uuid(prev,pending[app].uuid) ||
           (!proc_info(prev,&info) && info.state!=ZOMBIE && info.state!=UNUSED &&
            !strcmp(info.cmd,cmd))) return;
    }
    if(apps[app].command && starting_uuid(app)) return;
    int pid=fork();
    if(!pid) {
        proc_detach();
#ifndef EWWAYD_LEGACY
        if(native_mode) native_child_close();
#endif
        input_child_close();
        server_child_close();
        proc_exec(cmd);
        klog("SHELL_EXEC_FAIL\n");
        exit(1);
    }
    if(pid<0) klog("SHELL_FORK_FAIL\n");
    else {
        pending[app].pid=pid;
        pending[app].uuid=proc_get_uuid(pid);
        klog("SHELL_LAUNCH %d\n",app);
    }
}

static void label(graph_t *g,int x,int y,const char *s,int size,word color) {
    font_t *face=font;
    for(const unsigned char *c=(const unsigned char *)s; *c; c++)
        if(*c>=128 && chinese) { face=chinese; break; }
    if(face) graph_draw_text_font(g,x,y,s,face,size,color);
}
static void image(graph_t *g,int x,int y,graph_t *src) {
    if(src) graph_blt_alpha_cpu(src,0,0,src->w,src->h,g,x,y,src->w,src->h,255);
}

void shell_background(graph_t *g) {
    if(wall && g->w==wall->w && g->h==wall->h)
        memcpy(g->buffer,wall->buffer,g->w*g->h*4);
    else graph_clear(g,0xff183552);
}

void shell_paint(graph_t *g) {
    const word ink=0xff1e3049,muted=0xff66758a,paper=0xfff7f9fc;
    int mid=g->w/2,base=g->h-50;
    graph_fill_rect(g,0,0,g->w,40,0xff152539);
    image(g,16,7,logo);
    label(g,50,9,"EwokOS",17,0xffffffff);
    label(g,150,10,"Applications",15,0xffc9d6e7);
    label(g,g->w-235,10,ime ? "Pinyin":"ABC",15,0xff8bdccd);
    label(g,g->w-120,10,"Wayland",15,0xffe9edf6);
    graph_fill_round(g,mid-half_width,base-31,2*half_width,72,24,0x340b1727);
    graph_fill_round(g,mid-half_width,base-35,2*half_width,72,24,paper);
    for(int r=0;r<row_count;r++) {
        int i=rows[r];
        if(!apps[i].dock) continue;
        int x=mid+apps[i].dock;
        peer_t *p=find_app(i);
        if(!icons[i]) label(g,x-20,base-8,i==1 ? "Calc":apps[i].title,14,ink);
        image(g,x-22,base-24,icons[i]);
        if(p) graph_fill_round(g,x-8,base+24,16,4,2,p==focus ? 0xff246bd3:muted);
    }
    if(menu) {
        graph_fill_round(g,13,52,296,88+54*row_count,16,0x440b1727);
        graph_fill_round(g,12,48,296,88+54*row_count,16,paper);
        label(g,32,62,"APPLICATIONS",13,muted);
        for(int r=0;r<row_count;r++) {
            int i=rows[r],y=92+r*54;
            peer_t *p=find_app(i);
            image(g,30,y,icons[i]);
            label(g,88,y+10,apps[i].title,17,ink);
            if(p) graph_fill_circle(g,280,y+21,5,p==focus ? 0xff246bd3:muted);
            else if(!gk_mode) {
                char key[]={'F','2'+i,0};
                label(g,268,y+12,key,14,muted);
            }
        }
        label(g,32,99+row_count*54,gk_mode ? "Switch windows":"Alt + Tab     Switch windows",14,muted);
    }
    if(*composition) {
        int x=mid-216,y=base-130;
        graph_fill_round(g,x,y,432,82,14,0xff152539);
        label(g,x+16,y+9,composition,19,0xff8bdccd);
        if(phrase) label(g,x+16,y+42,choices,20,0xffffffff);
        else for(int i=0;i<6 && offset+3*i<(int)strlen(choices);i++) {
            char item[8]={'1'+i,' ',0};
            memcpy(item+2,choices+offset+3*i,3);
            label(g,x+16+i*68,y+42,item,19,0xffffffff);
        }
    }
}

int shell_mouse(int x,int y,int down) {
    if(pressed) { if(down<0) pressed=0; return 1; }
    if(down<=0) return 0;
#if defined(EWWAYD_LEGACY) || defined(EWWAYD_GK_NATIVE)
    if(y>=0 && y<40 && x>=desktop_w-248 && x<desktop_w-140) {
        shell_key(57,1,4);
    } else if(y>=0 && y<40 && x>=0 && x<270) {
#else
    if(y<40 && x<270) {
#endif
        menu=!menu;
        klog("SHELL_MENU %d\n",menu);
    } else if(menu) {
        menu=0;
        if(x>=12 && x<308 && y>=92) {
            int r=(y-92)/54;
            if(r<row_count) launch(rows[r]);
            else if(y<136+54*row_count) shell_cycle();
        }
    } else if(y>=desktop_h-85 && y<desktop_h-13 &&
              x>=desktop_w/2-half_width && x<desktop_w/2+half_width) {
        for(int r=0;r<row_count;r++) {
            int i=rows[r],dx=x-desktop_w/2-apps[i].dock;
            if(apps[i].dock && dx>=-35 && dx<35) { launch(i); break; }
        }
    }
    else return 0;
    redraw=pressed=1;
    return 1;
}

void shell_focus(peer_t *p) {
    (void)p;
    composition[0]=0;
    menu=0;
    redraw=1;
}

int shell_key(unsigned code,int down,unsigned mods) {
    if(!shell_enabled() || !down) return 0;
    if((mods&8) && code==15) { shell_cycle(); return 1; }
    for(int r=0;r<row_count;r++)
        if(code==60u+rows[r]) { launch(rows[r]); return 1; }
    if(code==1 && menu) { menu=0; redraw=1; return 1; }
    if((mods&4) && code==57) {
        ime=!ime;
        composition[0]=0;
        lookup();
        klog("IME_MODE %d\n",ime);
        return 1;
    }
    if(!ime || !focus || !focus->id[EW_TEXT] || (mods&(4|8|64))) return 0;
    size_t len=strlen(composition);
    if(code<128 && letters[code]) {
        if(len+1<sizeof(composition)) {
            composition[len]=letters[code];
            composition[len+1]=0;
        }
    } else if(!len) return 0;
    else if(code==14) composition[len-1]=0;
    else if(code==1) composition[0]=0;
    else if(code==12 || code==13) {
        if(code==12 && offset>=18) offset-=18;
        if(code==13 && !phrase && offset+18<(int)strlen(choices)) offset+=18;
        redraw=1;
        return 1;
    } else if(code==57 || code==28 || (code>=2 && code<=7)) {
        int i=code>=2 && code<=7 ? code-2:0;
        char han[4]={0};
        const char *s=composition;
        if(code!=28 && *choices) {
            if(phrase && !i) s=choices;
            else if(!phrase && offset+i*3<(int)strlen(choices)) {
                memcpy(han,choices+offset+i*3,3);
                s=han;
            } else return 1;
        }
        text_commit(focus,s);
        klog("IME_COMMIT\n");
        composition[0]=0;
    } else return 0;
    lookup();
    return 1;
}
