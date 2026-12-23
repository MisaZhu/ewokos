#include "wm.h"
#include "native.h"
#include "shell.h"
#ifndef EWWAYD_LEGACY
#include "session-query.h"
#endif
#include <ewoksys/kernel_tic.h>
#include <sys/random.h>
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
static struct {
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
typedef struct {
    int pid,cancel,slow;
    unsigned uuid,id,token;
    uint64_t began;
} launch_t;
static launch_t pending[APP_COUNT];
static unsigned last_mapped[APP_COUNT];
static const char *nsh_path=NSH;
static const char *const ids[APP_COUNT]={
    "org.ewokos.notes","org.ewokos.calc","org.ewokos.counter","org.ewokos.palette",
    "org.ewokos.gallery","org.ewokos.gomoku","org.ewokos.activity"
};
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
    const char *exe="/apps/ewwayd/ewwayd";
#ifdef EWWAYD_GK_NATIVE
    exe=shell_p4_path ? P4 "ewwayd":"/home/misa/wlnative/ewwayd";
    if(shell_p4_path==5 || shell_p4_path==6) {
#define GK_COMMAND(cmd) (shell_p4_path==6 ? "/home/misa/wlp6/" cmd : "/home/misa/wlp5/" cmd)
        exe=GK_COMMAND("ewwayd");
        nsh_path=apps[2].command=GK_COMMAND("wlnsh");
        apps[3].command=GK_COMMAND("palette");
        apps[4].command=GK_COMMAND("wlnsh --gallery");
        apps[5].command=GK_COMMAND("wlnsh --gomoku");
        apps[6].command=GK_COMMAND("wlnsh --activity");
#undef GK_COMMAND
    }
#else
    if(gk_mode) exe="/home/misa/wlp3e890/ewwayd";
#endif
    static char builtins[2][96];
    for(int i=0;i<2;i++) {
        snprintf(builtins[i],sizeof(builtins[i]),"%s app %s",exe,i ? "calc":"notes");
        apps[i].command=builtins[i];
    }
    int nsh=external && !vfs_get_by_name(nsh_path,&st);
    int palette=external && !vfs_get_by_name(apps[3].command,&st);
    half_width=80;
    for(int i=0;i<APP_COUNT;i++) {
        if(i>=2 && (apps[i].resource ?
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
    peer_t *found=NULL,*other=NULL;
    for(unsigned j=0;j<CLIENTS;j++) {
        connection_t *c=&clients[j];
        if(!c->pixels) continue;
        if(c->app!=(unsigned)i+1) {
            if(c->owner->app==(unsigned)i+1 && (!other || &c->peer==focus)) other=&c->peer;
            continue;
        }
        if(&c->peer==focus) return focus;
        found=&c->peer;
    }
    return found ? found:other;
}

static int matches(int i,const char *cmd) {
    const char *expected=apps[i].command;
    size_t len=strlen(expected);
    if(!strncmp(cmd,expected,len) && !cmd[len+strspn(cmd+len," ")]) return 1;
    if(!apps[i].resource) return 0;
    size_t base=strlen(nsh_path);
    if(strncmp(cmd,nsh_path,base) || cmd[base]!=' ') return 0;
    cmd+=base+strspn(cmd+base," ");
    len=strlen(apps[i].resource);
    return !strncmp(cmd,apps[i].resource,len) && !cmd[len+strspn(cmd+len," ")];
}

static int live(const procinfo_t *p) {
    return p->type==TASK_TYPE_PROC && p->state!=ZOMBIE && p->state!=UNUSED &&
        p->uid==(int)getuid() && p->gid==(int)getgid() && p->uuid;
}

static int existing(int i,procinfo_t *result) {
    int cap=syscall0(SYS_GET_PROCS_NUM);
    if(cap<=0 || cap>16384) return -1;
    cap+=32;
    procinfo_t *ps=malloc(cap*sizeof(*ps));
    if(!ps) return -1;
    int count=syscall2(SYS_GET_PROCS,cap,(ewokos_addr_t)ps);
    int found=count<0 || count>=cap ? -1:0;
    for(int j=0;j<count && j<cap;j++) {
        procinfo_t *p=&ps[j];
        if(p->uuid==last_mapped[i] || !live(p) || !matches(i,p->cmd)) continue;
        *result=*p;
        found=1;
        break;
    }
    free(ps);
    return found;
}

static void trace_start(int i,const char *stage) {
#ifdef EW_P5_TRACE
    launch_t *s=&pending[i];
    uint64_t now=kernel_tic_ms(0);
    klog("P5_START id=%u app=%s stage=%s t_ms=%llu elapsed_ms=%llu\n",
         s->id,ids[i],stage,(unsigned long long)now,(unsigned long long)(now-s->began));
#else
    (void)i;
    (void)stage;
#endif
}

static int number(const char **s,word *value,char sep) {
    const char *p=*s;
    uint64_t v=0;
    while(*p>='0' && *p<='9') {
        v=v*10+(*p++-'0');
        if(v>UINT32_MAX) return -1;
    }
    if(p==*s || *p!=sep) return -1;
    *value=v;
    *s=p+1;
    return 0;
}

/* This ABI lacks peer credentials. The process snapshot and one-use launch
 * token correlate windows; they do not authorize privileged operations. */
static int identify_peer(connection_t *c,word pid,word uuid,procinfo_t *info) {
#ifdef SO_PEERCRED
    struct ucred peer;
    uint32_t size=sizeof(peer);
    if(getsockopt(c->fd,SOL_SOCKET,SO_PEERCRED,&peer,&size) || size!=sizeof(peer) ||
       peer.pid!=pid || peer.uid!=getuid() || peer.gid!=getgid()) return -1;
#else
    (void)c;
#endif
    return pid>1 && pid<=INT32_MAX && !proc_info(pid,info) && live(info) &&
           info->uuid==uuid ? 0:-1;
}

int shell_identify(peer_t *p,const char *id) {
    connection_t *c=p->conn;
    const char *suffix=strchr(id,'@');
    if(!suffix) return 0;
    int i;
    for(i=0;i<APP_COUNT;i++)
        if(strlen(ids[i])==(size_t)(suffix-id) && !strncmp(ids[i],id,suffix-id)) break;
    if(i==APP_COUNT) return 0;
    const char *s=suffix+1;
    word token,pid,uuid;
    procinfo_t info;
    if(c->app || c->pixels || number(&s,&token,':') || number(&s,&pid,':') ||
       number(&s,&uuid,0) || identify_peer(c,pid,uuid,&info) || !matches(i,info.cmd)) return -1;
    launch_t *l=&pending[i];
    if(token && (token!=l->token || pid!=(word)l->pid || l->cancel)) return -1;
    if(l->pid && (pid!=(word)l->pid || l->token!=token || l->cancel)) return -1;
    if(token) l->token=0;
    c->app=i+1;
    c->app_pid=pid;
    c->app_uuid=uuid;
    if(l->pid) {
        c->start_id=l->id;
        l->uuid=uuid;
        trace_start(i,"identified");
    }
    return 0;
}

static int notice=-1;
static const char *message;
static uint64_t clear_at;
static void show(int i,const char *msg,unsigned duration) {
    notice=i;
    message=msg;
    clear_at=duration ? kernel_tic_ms(0)+duration:0;
    redraw=1;
}

void shell_limit(void) {
    if(shell_enabled()) show(-1,"Resource limit. Close a window.",5000);
}

void shell_window(peer_t *p,int mapped) {
    connection_t *c=p->conn;
    if(!c->app) return;
    int i=(int)c->app-1;
    if(mapped) {
        last_mapped[i]=c->app_uuid;
        if(pending[i].pid && pending[i].id==c->start_id) {
            trace_start(i,"mapped");
            pending[i]=(launch_t){0};
            if(notice==i) show(-1,NULL,0);
        }
        session_trace("mapped",c);
    }
    klog("SHELL_WINDOW %d %d %d %d %u %u\n",i,mapped,p->x,p->y,p->w,p->h);
}

static void cancel_start(void) {
    if(notice<0 || !pending[notice].pid) return;
    launch_t *l=&pending[notice];
    l->cancel=1;
    l->token=0;
    trace_start(notice,"cancel");
    /* Never signal a PID on a non-atomic process snapshot. Revoke the
     * in-flight registration and close it if identify already ran. */
    for(unsigned j=0;j<CLIENTS;j++)
        if(clients[j].fd>=0 && clients[j].start_id==l->id)
            clients[j].peer.failed=1;
    show(notice,"Cancelling",0);
}

void shell_tick(uint64_t now) {
    static uint64_t next;
    if(now<next) return;
    next=now+100;
    if(clear_at && now>=clear_at) show(-1,NULL,0);
    for(int i=0;i<APP_COUNT;i++) {
        launch_t *l=&pending[i];
        if(!l->pid) {
            if(i==notice && !clear_at) show(-1,NULL,0);
            continue;
        }
        procinfo_t info;
        if(proc_info(l->pid,&info) || !live(&info) ||
           (info.uuid!=l->uuid && !matches(i,info.cmd))) {
            trace_start(i,l->cancel ? "cancelled":"failed");
            if(notice==i) show(i,l->cancel ? "Cancelled":"Startup failed. Retry",4000);
            *l=(launch_t){0};
        } else if(!l->slow && !l->cancel && now-l->began>15000) {
            l->slow=1;
            trace_start(i,"waiting");
            if(notice==i) show(i,"Still loading",0);
        }
    }
    if(!message) for(int i=0;i<APP_COUNT;i++) if(pending[i].pid) {
        show(i,pending[i].cancel ? "Cancelling":pending[i].slow ? "Still loading":"Loading",0);
        break;
    }
}

static void launch(int app) {
    static unsigned next_id;
    menu=0;
    redraw=1;
    peer_t *p=find_app(app);
    if(p) { set_focus(p); return; }
    launch_t *l=&pending[app];
    if(l->pid) {
        show(app,l->cancel ? "Cancelling":l->slow ? "Still loading":"Loading",0);
        return;
    }
    unsigned free_slots=0;
    for(unsigned i=0;i<CLIENTS;i++) free_slots+=clients[i].fd<0;
    int free_links=0;
    for(unsigned i=0;i<LINKS;i++) free_links+=links[i].fd<0;
    if(!free_slots || !free_links) { shell_limit(); return; }
    *l=(launch_t){.id=++next_id,.began=kernel_tic_ms(0)};
    trace_start(app,"request");
    procinfo_t info;
    int present=existing(app,&info);
    if(present<0) { show(app,"Process check failed. Retry",4000); return; }
    show(app,"Loading",0);
    if(present) {
        l->pid=info.pid;
        l->uuid=info.uuid;
        trace_start(app,"external");
        return;
    }
    if(getentropy(&l->token,sizeof(l->token)) || !l->token) l->token=l->id;
    int pid=fork();
    if(!pid) {
        proc_detach();
#ifndef EWWAYD_LEGACY
        if(native_mode) native_child_close();
#endif
        input_child_close();
        server_child_close();
        char token[16],id[16];
        snprintf(token,sizeof(token),"%u",l->token);
        snprintf(id,sizeof(id),"%u",l->id);
        if(!setenv("EW_START_TOKEN",token) && !setenv("EW_START_ID",id) &&
           !setenv("EW_APP_ID",ids[app])) proc_exec(apps[app].command);
        klog("SHELL_EXEC_FAIL\n");
        exit(1);
    }
    if(pid<0) {
        trace_start(app,"fork_failed");
        show(app,"Fork failed. Retry",4000);
        klog("SHELL_FORK_FAIL\n");
    } else {
        l->pid=pid;
        l->uuid=proc_get_uuid(pid);
        trace_start(app,"fork");
        klog("SHELL_LAUNCH %d\n",app);
    }
}

/* Only resolve entries already visible in the launcher's application list.
 * Acknowledgement reports admission, not presentation of a first frame. */
int shell_request(unsigned action) {
    for(int i=0;i<row_count;i++) {
        int app=rows[i];
        if(action!=(unsigned)app+1) continue;
        launch(app);
        return find_app(app) || (pending[app].pid && !pending[app].cancel);
    }
    return 0;
}

#ifndef EWWAYD_LEGACY
int shell_cli(const char *name) {
    for(int i=0;i<APP_COUNT;i++) {
        if(strcmp(name,strrchr(ids[i],'.')+1)) continue;
        int accepted=0;
        word app=0;
        if(session_query(i+1,&accepted,&app) || app!=(word)i+1 || !accepted) return 1;
        printf("WL_ACCEPTED %s\n",ids[i]);
        return 0;
    }
    return 1;
}
#endif

static void label(graph_t *g,int x,int y,const char *s,int size,word color) {
    font_t *face=font;
    for(const unsigned char *c=(const unsigned char *)s; *c; c++)
        if(*c>=128 && chinese) { face=chinese; break; }
    if(face) graph_draw_text_font(g,x,y,s,face,size,color);
}
static void image(graph_t *g,int x,int y,graph_t *src) {
    if(src) graph_blt_alpha_cpu(src,0,0,src->w,src->h,g,x,y,src->w,src->h,255);
}

void shell_restore(graph_t *g,grect_t r) {
    grect_t screen={0,0,g->w,g->h};
    if(!grect_insect(&screen,&r)) return;
    if(!wall || g->w!=wall->w || g->h!=wall->h) {
        graph_fill_rect(g,r.x,r.y,r.w,r.h,0xff183552);
        return;
    }
    for(int y=r.y;y<r.y+r.h;y++)
        memcpy(g->buffer+y*g->w+r.x,wall->buffer+y*g->w+r.x,r.w*4);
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
    if(g->w>=752) {
        label(g,284,10,"Overview",15,0xffe9edf6);
        for(int i=0;i<2;i++) {
            graph_fill_round(g,380+i*46,5,40,30,7,i==wm_space ? 0xff246bd3:0xff344863);
            label(g,395+i*46,10,i ? "2":"1",15,0xffffffff);
        }
    }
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
    if(message) {
        int x=mid-210,y=base-98;
        graph_fill_round(g,x,y,420,50,14,0xff152539);
        char status[80];
        snprintf(status,sizeof(status),"%s  %s",notice<0 ? "":apps[notice].title,message);
        label(g,x+16,y+15,status,15,paper);
        if(notice>=0 && pending[notice].pid && !pending[notice].cancel)
            label(g,x+340,y+15,"Cancel",15,0xffffb68a);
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
    if(desktop_w>=752 && y>=0 && y<40 && x>=270 && x<470) {
        menu=0;
        if(x<378) wm_toggle();
        else wm_switch(x>=424,0);
        return 1;
    }
    if(message && !*composition && y>=desktop_h-148 && y<desktop_h-98 &&
       x>=desktop_w/2-210 && x<desktop_w/2+210) {
        if(notice>=0 && pending[notice].pid) {
            if(x>=desktop_w/2+110) cancel_start();
        } else if(notice>=0) launch(notice);
        else show(-1,NULL,0);
        pressed=1;
        return 1;
    }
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
    if(wm_key(code,mods)) return 1;
    if((mods&8) && code==15) { shell_cycle(); return 1; }
    for(int r=0;r<row_count;r++)
        if(code==60u+rows[r]) { launch(rows[r]); return 1; }
    if(code==1 && menu) { menu=0; redraw=1; return 1; }
    if(code==1 && !*composition && notice>=0 && pending[notice].pid) { cancel_start(); return 1; }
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

void shell_overview(graph_t *g) {
    graph_fill_rect(g,0,0,g->w,g->h,0xff122138);
    label(g,48,24,"Windows   /   Choose a window to restore it",20,0xffe9edf6);
    label(g,g->w-120,26,"Close",17,0xff8bdccd);
    for(int i=0;i<wm_count;i++) {
        peer_t *p=wm_stack[i];
        connection_t *c=p->conn;
        grect_t r=wm_card(i);
        if(r.w<=0 || r.h<=0) continue;
        graph_fill_round(g,r.x,r.y,r.w,r.h,12,c->minimized ? 0xff405068:0xff294567);
        if(r.w<48 || r.h<56) continue;
        int w=r.w-20,h=r.h-44;
        if(w*(int)p->h>h*(int)p->w) w=h*p->w/p->h;
        else h=w*p->h/p->w;
        graph_t src={.buffer=c->pixels,.w=p->w,.h=p->h,.clip={0,0,p->w,p->h}};
        graph_blt_fit_cpu(&src,0,0,p->w,p->h,g,r.x+(r.w-w)/2,r.y+34+(r.h-44-h)/2,w,h);
        char caption[96];
        snprintf(caption,sizeof(caption),"%d  %s%s",c->workspace+1,c->minimized ? "[-] ":"",
                 c->title[0] ? c->title:"Wayland");
        if((r.w-20)/13<(int)sizeof(caption)) caption[(r.w-20)/13]=0;
        label(g,r.x+10,r.y+8,caption,15,0xffe9edf6);
    }
}
