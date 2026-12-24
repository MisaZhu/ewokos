#include "lock.h"
#include "capture.h"
#include "state.h"
#include "shell.h"
#include "chrome.h"
#include "touch.h"
#include "native.h"
#include <ewoksys/kernel_tic.h>
#include <stdlib.h>

/* One US seat. The keymap is self-contained: clients need no include
 * directory. XKB uses evdev + 8, wl_keyboard.key uses evdev directly. */
#define US_KEYS(X) \
 X(9,Escape) X(10,1,exclam) X(11,2,at) X(12,3,numbersign) X(13,4,dollar) \
 X(14,5,percent) X(15,6,asciicircum) X(16,7,ampersand) X(17,8,asterisk) \
 X(18,9,parenleft) X(19,0,parenright) X(20,minus,underscore) X(21,equal,plus) \
 X(22,BackSpace) X(23,Tab,ISO_Left_Tab) X(24,q,Q) X(25,w,W) X(26,e,E) \
 X(27,r,R) X(28,t,T) X(29,y,Y) X(30,u,U) X(31,i,I) X(32,o,O) X(33,p,P) \
 X(34,bracketleft,braceleft) X(35,bracketright,braceright) X(36,Return) \
 X(37,Control_L) X(38,a,A) X(39,s,S) X(40,d,D) X(41,f,F) X(42,g,G) \
 X(43,h,H) X(44,j,J) X(45,k,K) X(46,l,L) X(47,semicolon,colon) \
 X(48,apostrophe,quotedbl) X(49,grave,asciitilde) X(50,Shift_L) \
 X(51,backslash,bar) X(52,z,Z) X(53,x,X) X(54,c,C) X(55,v,V) X(56,b,B) \
 X(57,n,N) X(58,m,M) X(59,comma,less) X(60,period,greater) X(61,slash,question) \
 X(62,Shift_R) X(63,KP_Multiply) X(64,Alt_L) X(65,space) X(66,Caps_Lock) \
 X(67,F1) X(68,F2) X(69,F3) X(70,F4) X(71,F5) X(72,F6) X(73,F7) X(74,F8) \
 X(75,F9) X(76,F10) X(77,Num_Lock) X(78,Scroll_Lock) X(79,KP_7) X(80,KP_8) \
 X(81,KP_9) X(82,KP_Subtract) X(83,KP_4) X(84,KP_5) X(85,KP_6) X(86,KP_Add) \
 X(87,KP_1) X(88,KP_2) X(89,KP_3) X(90,KP_0) X(91,KP_Decimal) X(94,less,greater) \
 X(95,F11) X(96,F12) X(104,KP_Enter) X(105,Control_R) X(106,KP_Divide) \
 X(107,Print) X(108,Alt_R) X(110,Home) X(111,Up) X(112,Prior) X(113,Left) \
 X(114,Right) X(115,End) X(116,Down) X(117,Next) X(118,Insert) X(119,Delete) \
 X(127,Pause) X(133,Super_L) X(134,Super_R) X(135,Menu)
#ifndef EWWAYD_LEGACY
#define CODE(k,...) "<K" #k ">=" #k ";"
#define SYM(k,...) "key <K" #k "> { [ " #__VA_ARGS__ " ] };\n"
static const char keymap[] =
    "xkb_keymap {\nxkb_keycodes \"evdev\" { minimum=8; maximum=255;\n"
    US_KEYS(CODE)
    "};\nxkb_types \"basic\" {"
    "type \"ONE_LEVEL\" { modifiers=None; map[None]=Level1; };"
    "type \"TWO_LEVEL\" { modifiers=Shift; map[Shift]=Level2; };"
    "type \"ALPHABETIC\" { modifiers=Shift+Lock; map[Shift]=Level2; "
    "map[Lock]=Level2; map[Shift+Lock]=Level1; }; };\n"
    "xkb_compatibility \"basic\" {};\nxkb_symbols \"us\" {\n"
    US_KEYS(SYM)
    "modifier_map Shift { Shift_L, Shift_R }; modifier_map Control { Control_L, Control_R };"
    "modifier_map Mod1 { Alt_L, Alt_R }; modifier_map Mod4 { Super_L, Super_R };"
    "modifier_map Lock { Caps_Lock }; modifier_map Mod2 { Num_Lock }; };\n};\n";
#endif
#define KNOWN(k,...) [k-8]=1,
static const unsigned char supported[256]={ US_KEYS(KNOWN) };

static peer_t *pointer, *grab, *keyboard, *restore;
static int x,y, last_x,last_y, located, active=1, decorating;
static word button, locked, pointer_id;
static unsigned char held[256];
static int lock_press,lock_x,lock_y;

static int host_fd=-1;
void input_child_close(void) {
    if(host_fd>=0) close(host_fd);
}

static int send_keymap(peer_t *p) {
#ifdef EWWAYD_LEGACY
    /* Private legacy demo clients have no fd-backed keymap transport. */
    return queue(p,p->id[KEYBOARD],0,(word[]){0},1);
#else
    int fd=memfd_create("ewwayd-us",0);
    if(fd<0) return -1;
    if(ftruncate(fd,sizeof(keymap))) { close(fd); return -1; }
    void *data=mmap(NULL,sizeof(keymap),PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    if(data==MAP_FAILED) { close(fd); return -1; }
    memcpy(data,keymap,sizeof(keymap));
    if(munmap(data,sizeof(keymap))) { close(fd); return -1; }
    return queue_fd(p,p->id[KEYBOARD],0,(word[]){1,sizeof(keymap)},2,fd);
#endif
}

/* Evaluate arguments once: serials and timestamps are stateful. */
#define EMIT(p,kind,op,...) do { word msg[]={__VA_ARGS__}; \
    if(queue((p),(p)->id[kind],op,msg,sizeof(msg)/sizeof(word))) (p)->failed=1; \
} while(0)

static word depressed(void) {
    return (held[42] || held[54] ? 1:0) | (held[29] || held[97] ? 4:0) |
           (held[56] || held[100] ? 8:0) | (held[125] || held[126] ? 64:0);
}
static void modifiers(void) {
    EMIT(keyboard,KEYBOARD,4,next_serial(),depressed(),0,locked,0);
}

void input_focus(peer_t *old,peer_t *now) {
    if(shell_enabled() && old!=now) shell_focus(now);
    if(!active || !now || !now->id[KEYBOARD]) now=NULL;
    if(keyboard==now) return;
    if(keyboard) EMIT(keyboard,KEYBOARD,2,next_serial(),keyboard->id[SURFACE]);
    keyboard=now;
    if(!now) return;
    word args[259]={next_serial(),now->id[SURFACE],0};
    unsigned n=3;
    for(unsigned i=1;i<256;i++) if(held[i]) args[n++]=i;
    args[2]=(n-3)*4;
    if(queue(now,now->id[KEYBOARD],1,args,n)) now->failed=1;
    modifiers();
}

static const char plain[]="1234567890-=" "qwertyuiop[]" "asdfghjkl;'" "`" "\\zxcvbnm,./";
static const char upper[]="!@#$%^&*()_+" "QWERTYUIOP{}" "ASDFGHJKL:\"" "~" "|ZXCVBNM<>?";
static const unsigned char codes[]={
    2,3,4,5,6,7,8,9,10,11,12,13,16,17,18,19,20,21,22,23,24,25,26,27,
    30,31,32,33,34,35,36,37,38,39,40,41,43,44,45,46,47,48,49,50,51,52,53
};

/* The raw keyboard stream remains evdev. Only an active text context
 * opts into UTF-8 commits from this US layout. */
static void printable(peer_t *p,unsigned code) {
    unsigned mods=depressed();
    if(!p->id[EW_INPUT] || !text_enabled(p) || (mods&(4|8|64))) return;
    if(code==57) { text_commit(p," "); return; }
    for(unsigned i=0;i<sizeof(codes);i++) if(code==codes[i]) {
        int shifted=(mods&1)!=0;
        if((locked&2) && plain[i]>='a' && plain[i]<='z') shifted=!shifted;
        char s[2]={shifted ? upper[i]:plain[i],0};
        text_commit(p,s);
        return;
    }
}

static void key(xevent_t *ev) {
    /* v1 has no repeat_info. Leave repeat to the client. Never reconstruct
     * physical transitions from XIM text or from translated key_code. */
    word code=ev->value.im.evdev;
    if(!active || code>=256 || !supported[code]) return;
    if(ev->state!=XIM_STATE_PRESS && ev->state!=XIM_STATE_RELEASE) return;
    int down=ev->state==XIM_STATE_PRESS;
    if(held[code]==down) return;
    if(lock_active()) {
        held[code]=down;
        if(!down) return;
        if(code==58) { locked^=2; return; }
        if(depressed()&(4|8|64)) return;
        if(code==28 || code==96) lock_key(13);
        else if(code==14 || code==111) lock_key(8);
        else if(code==1) lock_key(27);
        else if(code==57) lock_key(' ');
        else for(unsigned i=0;i<sizeof(codes);i++) if(codes[i]==code) {
            int shift=(depressed()&1)!=0;
            if((locked&2) && plain[i]>='a' && plain[i]<='z') shift=!shift;
            lock_key(shift ? upper[i]:plain[i]);
            break;
        }
        return;
    }
#ifndef EWWAYD_LEGACY
    if(native_mode && down && code==31 && (depressed()&12)==12) {
        native_standby(1);
        return;
    }
#endif
    if(native_mode && down && code==38 && ((depressed()&12)==12 || (depressed()&64))) {
        lock_start();
        return;
    }
    if(down && capture_active() && code!=29 && code!=97 && code!=56 && code!=100 && code!=125 && code!=126) {
        capture_key(code);
        return;
    }
    if(down && code==1 && drag_active()) { drag_cancel(); return; }
    /* Consume shortcuts before adding them to the enter key array. Their
     * corresponding release will be filtered by the held-state check. */
    if(shell_enabled() && shell_key(code,down,depressed())) return;
    word before=depressed(), locks=locked;
    held[code]=down;
    if(down && code==58) locked^=2;
    if(down && code==69) locked^=16;
    if(!keyboard) return;
    EMIT(keyboard,KEYBOARD,3,next_serial(),kernel_tic_ms(0),code,down);
    if(before!=depressed() || locks!=locked) modifiers();
    if(down) printable(keyboard,code);
}

/* Legacy hid_keybd/xim_none supplies translated characters, not raw key
 * transitions. Emit a complete tap for each text press, including repeats.
 * No release is inferred from the next character or from idle time. */
static void translated(xevent_t *ev) {
    if(ev->state!=XIM_STATE_PRESS) return;
    int value=ev->value.im.value;
    if(lock_active()) { lock_key(value); return; }
    if(capture_active()) { capture_key(value==27 ? 1:value==13 ? 28:0); return; }
    char han[4];
    if(x_ime_utf8(value,han)) {
        if(text_enabled(keyboard)) text_commit(keyboard,han);
        return;
    }
    unsigned code=0,mod=0;
    switch(value) {
    case 1: mod=29; code=30; break; /* Ctrl+A */
    case 3: mod=29; code=46; break; /* Ctrl+C */
    case 22: mod=29; code=47; break; /* Ctrl+V */
    case 8: case 127: code=14; break;
    case 9: code=15; break;
    case 10: case 13: code=28; break;
    case 27: code=1; break;
    case 32: code=57; break;
    case 4: code=106; break;
    case 19: code=105; break;
    case 5: code=103; break;
    case 24: code=108; break;
    default:
        for(unsigned i=0;i<sizeof(codes);i++) {
            if(value==plain[i]) { code=codes[i]; break; }
            if(value==upper[i]) { code=codes[i]; mod=42; break; }
        }
    }
    if(!code || held[code]) return;
    xevent_t tap={.type=XEVT_IM,.state=XIM_STATE_PRESS};
    if(mod && held[mod]) mod=0;
    if(mod) { tap.value.im.evdev=mod; key(&tap); }
    tap.value.im.evdev=code;
    key(&tap);
    tap.state=XIM_STATE_RELEASE;
    key(&tap);
    if(mod) { tap.value.im.evdev=mod; key(&tap); }
}

static void point(peer_t *p) {
    if(p && !p->id[POINTER]) p=NULL;
    int u=p ? x-p->x:0, v=p ? y-p->y:0;
    word surface=0;
    if(p && p==grab) {
        /* Pointer capture is surface-specific, even for a parent and
         * popup owned by the same client. Keep coordinates local. */
        surface=pointer_id;
        if(surface==p->id[POP_SURFACE]) {
            u-=p->conn->popup.x;
            v-=p->conn->popup.y;
        }
    } else if(p) surface=pointer_surface(p,&u,&v);
    if(pointer!=p || pointer_id!=surface) {
        if(pointer) EMIT(pointer,POINTER,1,next_serial(),pointer_id);
        pointer=p;
        pointer_id=surface;
        if(p) EMIT(p,POINTER,0,next_serial(),surface,u*256,v*256);
    } else if(p && (u!=last_x || v!=last_y)) {
        EMIT(p,POINTER,2,kernel_tic_ms(0),u*256,v*256);
    }
    last_x=u; last_y=v;
}

peer_t *input_drag_origin(peer_t *link,word surface,word serial) {
    if(!grab || !serial || grab->press_serial!=serial || grab->conn->owner!=link->conn ||
       pointer_id!=surface || !surface || lock_active() || grab!=focus) return NULL;
    peer_t *origin=grab;
    grab->press_serial=0;
    grab=NULL;
    point(NULL);
    return origin;
}

void input_refresh(void) {
    if(drag_active()) { drag_motion(x,y,0); return; }
    point(lock_active() || capture_active() || !active || !located || decorating ? NULL:grab ? grab:hit_test(x,y));
}

static void release(void) {
    if(grab) {
        EMIT(grab,POINTER,3,next_serial(),kernel_tic_ms(0),button,0);
        grab->press_serial=0;
    }
    grab=NULL;
    button=0;
}

void input_reset_seat(void) {
    drag_cancel();
    touch_abort();
    release();
    point(NULL);
    desktop_cancel();
    memset(held,0,sizeof(held));
    lock_press=located=decorating=locked=0;
}

void input_popup_leave(peer_t *p) {
    drag_unmap(p,p->id[POP_SURFACE]);
    touch_leave(p);
    if(pointer==p && pointer_id==p->id[POP_SURFACE]) {
        if(grab==p) release();
        point(NULL);
    }
}

void input_leave(peer_t *p) {
    drag_unmap(p,0);
    touch_leave(p);
    if(restore==p) restore=NULL;
    if(grab==p) release();
    if(pointer==p) point(NULL);
    if(keyboard==p) input_focus(p,NULL);
}

static void handle(xwin_t *w,xevent_t *ev) {
    /* XWin can still route an old capture to an unfocused host until
     * physical button-up. Never let it restart a nested grab. */
    if(!active) return;
    if(ev->type==XEVT_IM) {
        /* Old xim_none leaves the padding now occupied by evdev uninitialized. */
        if(gk_mode) translated(ev);
        else key(ev);
        return;
    }
    if(ev->type!=XEVT_MOUSE || ev->state==MOUSE_STATE_CLICK ||
            ev->state==MOUSE_STATE_DOUBLE_CLICK) return;
    gpos_t pos={ev->value.mouse.x,ev->value.mouse.y};
    if(w) pos=xwin_get_inside_pos(w,pos.x,pos.y);
    x=pos.x; y=pos.y; located=1;
    int b=ev->value.mouse.button;
    int down=ev->state==MOUSE_STATE_DOWN && !button && !decorating;
    int up=ev->state==MOUSE_STATE_UP;
    if(lock_active()) {
        if(down && b==MOUSE_BUTTON_LEFT) { lock_press=1; lock_x=x; lock_y=y; }
        if(abs(x-lock_x)>touch_dp(8) || abs(y-lock_y)>touch_dp(8)) lock_press=0;
        if(up && lock_press) {
            lock_press=0;
            lock_tap(lock_x,lock_y);
        }
        return;
    }
    if(capture_active()) {
        if(up) decorating=0;
        capture_pointer(x,y,down ? 1:up ? -1:0);
        return;
    }
    if(drag_active()) {
        drag_motion(x,y,up);
        if(up) { release(); input_refresh(); }
        return;
    }
    if(desktop_mouse(x,y,down ? 1:up ? -1:0)) {
        if(lock_active()) return;
        if(grab) release();
        /* Hover over an input overlay consumes motion, never the next
         * press. Capture only begins on a real button transition. */
        if(up) decorating=0;
        else if(down) decorating=1;
        input_refresh();
        return;
    }
    decorating=0;
    input_refresh();
    if(up) { release(); input_refresh(); return; }
    if(!pointer) return;
    if(b>=MOUSE_BUTTON_SCROLL_UP && b<=MOUSE_BUTTON_SCROLL_RIGHT) {
        int horizontal=b>=MOUSE_BUTTON_SCROLL_LEFT;
        int sign=(b==MOUSE_BUTTON_SCROLL_UP || b==MOUSE_BUTTON_SCROLL_LEFT) ? -1:1;
        EMIT(pointer,POINTER,4,kernel_tic_ms(0),horizontal,sign*10*256);
    } else if(down) {
        button=b==MOUSE_BUTTON_RIGHT ? 273:b==MOUSE_BUTTON_MID ? 274:272;
        grab=pointer;
        grab->press_serial=next_serial();
        EMIT(grab,POINTER,3,grab->press_serial,kernel_tic_ms(0),button,1);
    }
}

static void blur(xwin_t *w) {
    (void)w;
    /* A hide can be followed by an unfocus notification. Keep the
     * original restoration target until it unmaps or focus returns. */
    if(!active) return;
    drag_cancel();
    active=located=decorating=0;
    release();
    point(NULL);
    desktop_cancel();
    memset(held,0,sizeof(held));
    locked=0;
    restore=focus;
    set_focus(NULL);
}

static void activate(xwin_t *w) {
    (void)w;
    active=1;
    if(!focus && restore) set_focus(restore);
    restore=NULL;
    input_focus(NULL,focus);
}

void input_standby(int asleep) {
    if(asleep) blur(NULL);
    else activate(NULL);
}

void input_native(xevent_t *ev) {
#ifndef EWWAYD_LEGACY
    if(native_sleeping()) {
        if((ev->type==XEVT_IM && ev->state==XIM_STATE_PRESS) ||
           (ev->type==XEVT_MOUSE && ev->state==MOUSE_STATE_DOWN))
            native_standby(0);
        return;
    }
#endif
    handle(NULL,ev);
}

void input_init(xwin_t *w) {
    if(!w) return;
    host_fd=w->fd;
    w->on_event=handle;
    w->on_focus=activate;
    w->on_unfocus=blur;
    w->on_hide=blur;
}

int input_bind(peer_t *p) {
    if(p->conn->version[SEAT]>=2) {
        word name[3]={6};
        memcpy(name+1,"seat0",6);
        if(queue(p,p->id[SEAT],1,name,3)) return -1;
    }
    return queue(p,p->id[SEAT],0,(word[]){native_mode ? 7u:3u},1);
}

int input_request(peer_t *p,unsigned kind,unsigned op,const word *a,unsigned n) {
    if(kind!=SEAT && p->conn->version[SEAT]>=3 && !n && op==(unsigned)(kind==POINTER)) {
        if(kind==POINTER && pointer && pointer->conn->owner==p->conn) { release(); pointer=NULL; pointer_id=0; }
        if(kind==KEYBOARD && keyboard && keyboard->conn->owner==p->conn) keyboard=NULL;
        if(kind==TOUCH) for(unsigned i=0;i<CLIENTS;i++)
            if(clients[i].owner==p->conn) touch_leave(&clients[i].peer);
        return remove_id(p,&p->id[kind]);
    }
    /* The desktop retains its system cursor theme. Consume client cursor
     * buffers and callbacks without ever promoting the surface to a window. */
    if(kind==POINTER && op==0 && n==4)
        return !a[1] || auxiliary(p,a[1],ROLE_CURSOR) ? 0:-1;
    if(kind!=SEAT || n!=1 || op>2) return -1;
    if(op==2) return native_mode ? create(p,TOUCH,a[0]):-1;
    if(create(p,op ? KEYBOARD:POINTER,a[0])) return -1;
    if(op) {
        if(send_keymap(p)) return -1;
        if(p->conn->version[SEAT]>=4 && queue(p,p->id[KEYBOARD],5,(word[]){0,0},2)) return -1;
        if(focus && focus->conn->owner==p->conn) input_focus(NULL,focus);
    } else input_refresh();
    return p->failed ? -1:0;
}
