#include "lock.h"
#include "capture.h"
#include "productivity.h"
#include "wm.h"
#include "shell.h"
#include "chrome.h"
#include <ewoksys/session.h>
#include <ewoksys/kernel_tic.h>
#include <tinyjson/tinyjson.h>
#include <font/font.h>

/* The sole compositor owns both the prompt and seat. Never create a
 * password surface or forward password edits to IME/clipboard clients. */
static int active,login,available,shift;
static char user[SESSION_USER_MAX],password[SESSION_PSWD_MAX];
static size_t used;
static peer_t *saved;
static font_t *font;
static const char *error;
static uint64_t retry;

int lock_active(void) { return active; }
int lock_available(void) { return available; }
void lock_forget(peer_t *p) { if(p==saved) saved=NULL; }

static void clear_secret(void) {
    volatile char *s=password;
    for(unsigned i=0;i<sizeof(password);i++) s[i]=0;
    used=shift=0;
}

static int ready(void) {
    session_info_t info;
    if(!native_mode || !font || ui_width()<336 || ui_height()<310 ||
       session_get_by_uid(getuid(),&info) || info.uid!=(int)getuid() ||
       info.gid!=(int)getgid() || !info.user[0]) return 0;
    memcpy(user,info.user,sizeof(user));
    user[sizeof(user)-1]=0;
    /* No account lock if the service is missing or accepts an empty password. */
    return session_check(user,"",&info)==SESSION_ERR_PWD;
}

int lock_start(void) {
    if(active) return 0;
    available=ready();
    if(!available) { klog("WL_LOCK_UNAVAILABLE\n"); return -1; }
    saved=focus;
    active=1;
    capture_cancel();
    tools_secure();
    clear_secret();
    error=NULL;
    retry=0;
    input_reset_seat();
    popup_click(-1,-1);
    wm_overview=0;
    if(focus) set_focus(NULL);
    else shell_focus(NULL);
    redraw=1;
    klog("WL_LOCKED\n");
    return 0;
}

int lock_init(void) {
    font=font_new("Roboto-Medium",true);
    available=ready();
    json_var_t *config=json_parse_file("/etc/display.json");
    if(config) {
        login=json_get_int_def(config,"wayland_login",0)==1;
        json_var_unref(config);
    }
    /* An explicitly required login must not fall through to the desktop. */
    if(login && lock_start()) return -1;
    return 0;
}

void lock_finish(void) {
    clear_secret();
    if(font) font_free(font);
    font=NULL;
}

static void submit(void) {
    if(!used || kernel_tic_ms(0)<retry) return;
    session_info_t info={0};
    /* An account may be disabled or become passwordless while locked. */
    int result=session_check(user,"",&info)==SESSION_ERR_PWD ?
               session_check(user,password,&info):-1;
    clear_secret();
    if(result || info.uid!=(int)getuid() || info.gid!=(int)getgid() || strcmp(user,info.user)) {
        error=result==SESSION_ERR_PWD ? "Incorrect password. Try again.":"Sign-in unavailable. Retry later.";
        retry=kernel_tic_ms(0)+1000;
        klog("WL_LOCK_DENIED\n");
        return;
    }
    input_reset_seat();
    active=login=0;
    peer_t *p=saved;
    saved=NULL;
    if(!p || !scene_visible(p)) {
        p=NULL;
        for(int i=wm_count-1;i>=0;i--) if(scene_visible(wm_stack[i])) { p=wm_stack[i]; break; }
    }
    set_focus(p);
    klog("WL_UNLOCKED\n");
}

void lock_key(int ch) {
    if(!active) return;
    redraw=1;
    if(ch==13 || ch==10) { submit(); return; }
    error=NULL;
    if(ch==27) clear_secret();
    else if(ch==8 || ch==127) {
        if(used) password[--used]=0;
    } else if(ch>=32 && ch<127) {
        if(used+1<sizeof(password)) password[used++]=ch;
        else { clear_secret(); error="Password too long. Try again."; }
    }
}

/* Identical layout for physical US printable characters and the on-screen
 * keyboard. Blank cells on the last row are larger touch controls. */
static const char *const rows[2][4]={
    {"`1234567890-=","qwertyuiop[]\\","asdfghjkl;'", "zxcvbnm,./"},
    {"~!@#$%^&*()_+","QWERTYUIOP{}|","ASDFGHJKL:\"", "ZXCVBNM<>?"}
};
typedef struct { int x,y,w,h; } layout_t;
static layout_t layout(void) {
    int w=(ui_width()-24)/13, h=(ui_height()-158)/5;
    if(w>58) w=58;
    if(h>50) h=50;
    return (layout_t){(ui_width()-13*w)/2,(ui_height()-5*h+132)/2,w,h};
}

void lock_tap(int x,int y) {
    layout_t b=layout();
    x=ui_logical(x)-b.x; y=ui_logical(y)-b.y;
    if(!active || x<0 || x>=13*b.w || y<0 || y>=5*b.h) return;
    int i=x/b.w,j=y/b.h;
    if(j<4) {
        if(i<(int)strlen(rows[shift][j])) {
            lock_key(rows[shift][j][i]);
            shift=0;
        } else if(j==2) lock_key(8);
        else { shift=!shift; redraw=1; }
    } else lock_key(i<3 ? 27:i<9 ? ' ':13);
}

static void label(graph_t *g,int x,int y,int w,int h,const char *s,int size,word color) {
    graph_draw_text_font_align(g,dp(x),dp(y),dp(w),dp(h),s,font,sp(size),color,FONT_ALIGN_CENTER);
}
static void button(graph_t *g,layout_t b,int i,int j,int n,const char *s,word color) {
    int x=b.x+i*b.w,y=b.y+j*b.h,w=n*b.w;
    ui_round(g,x+2,y+2,w-4,b.h-4,6,color);
    label(g,x,y,w,b.h,s,b.h<38 ? 13:17,0xfff3f7ff);
}
void lock_paint(graph_t *g) {
    layout_t b=layout();
    int x=b.x,w=b.w*13,y=b.y-136;
    ui_rect(g,0,0,ui_width(),ui_height(),0xff101a2c);
    label(g,x,y,w,24,login ? "EwokOS   /   Sign in":"EwokOS   /   Locked",15,0xff89baff);
    label(g,x,y+26,w,30,user,23,0xfff3f7ff);
    ui_round(g,x+2,y+62,w-4,38,8,0xff1f314b);
    char mask[SESSION_PSWD_MAX];
    size_t count=used>24 ? 24:used;
    memset(mask,'*',count);
    mask[count]=0;
    label(g,x,y+62,w,38,used ? mask:"Password",18,0xffe7f2ff);
    if(error) label(g,x,y+103,w,25,error,14,0xffffb39f);
    for(int j=0;j<4;j++)
        for(int i=0;rows[shift][j][i];i++)
            button(g,b,i,j,1,(char[]){rows[shift][j][i],0},0xff263d5c);
    button(g,b,11,2,2,"Del",0xff435779);
    button(g,b,10,3,3,"Shift",shift ? 0xff24786f:0xff435779);
    button(g,b,0,4,3,"Clear",0xff435779);
    button(g,b,3,4,6,"Space",0xff263d5c);
    button(g,b,9,4,4,login ? "Sign in":"Unlock",0xff2069c6);
}
