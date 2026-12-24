#include "lock.h"
#include "capture.h"
#include "touch.h"
#include "wm.h"
#include "native.h"
#include "shell.h"
#include "chrome.h"
#include "panel.h"
#include "p17.h"
#include <ewoksys/klog.h>
#include <ewoksys/kernel_tic.h>
#include <stdlib.h>

/* Legacy nested builds omit native.o and have no display standby. */
#ifdef EWWAYD_LEGACY
#define native_sleeping() 0
#endif

typedef struct { int x,y; } point_t;
#include "touch-menu.inc"

typedef struct {
    peer_t *peer,*editor;
    word surface,token;
    unsigned active;
    int primary,multiple,moved,held,drag,raw,blocked,overlay,handle,shot;
    point_t origin,points[10];
    peer_t *title;
    int dock,edge,system,claimed;
    unsigned trio;
    point_t start[10];
    uint64_t began;
} sequence_t;

static sequence_t seq;
static gk_frame_t frame;
static uint64_t last_record;

static void pointer(int state,point_t pt) {
    xevent_t e={.type=XEVT_MOUSE,.state=state};
    e.value.mouse.x=pt.x;
    e.value.mouse.y=pt.y;
    e.value.mouse.button=MOUSE_BUTTON_LEFT;
    input_native(&e);
}

static void cancel(void) {
    chrome_touch(0,0,0);
    sequence_t old=seq;
    seq=(sequence_t){0};
    if(old.raw && old.peer) queue(old.peer,old.peer->id[TOUCH],4,NULL,0);
    /* A lock transition resets the pointer seat itself. Replaying the old
     * release here could re-enter the same lock button from its callback. */
    if(old.drag && !lock_active() && !capture_active()) {
        desktop_cancel();
        pointer(MOUSE_STATE_UP,old.points[old.primary]);
    }
}

void touch_abort(void) {
    p17_context_dismiss();
    capture=0;
    frame=(gk_frame_t){0};
    cancel();
}

void touch_leave(peer_t *p) {
    if(context.window==p) p17_context_dismiss();
    if(seq.peer==p || seq.editor==p || seq.title==p) touch_abort();
}

int touch_active(void) { return frame.down || frame.expected || seq.active; }

static point_t local(point_t pt) {
    peer_t *p=seq.peer;
    pt.x-=p->x;
    pt.y-=p->y;
    if(seq.surface==p->id[POP_SURFACE]) {
        pt.x-=p->conn->popup.x;
        pt.y-=p->conn->popup.y;
    }
    return pt;
}

static void gesture(word kind,point_t pt,int dx,int dy) {
    peer_t *p=seq.peer;
    if(!seq.raw || !p->id[GESTURE]) return;
#ifdef EW_P7_INJECT
    klog("P17_APP_GESTURE kind=%u\n",kind);
#endif
    pt=local(pt);
    queue(p,p->id[GESTURE],0,(word[]){seq.surface,kernel_tic_ms(0),kind,
          pt.x*256,pt.y*256,dx,dy},7);
}

static int distance(point_t a,point_t b) {
    int x=a.x-b.x,y=a.y-b.y;
    unsigned square=x*x+y*y;
    unsigned lo=0,hi=32768;
    while(lo+1<hi) {
        unsigned m=(lo+hi)/2;
        if(m*m<=square) lo=m;
        else hi=m;
    }
    return lo;
}

/* A single sequence stays on the first surface, including motion outside
 * its bounds. Two-finger deltas use complete frames, not individual edges. */
static void update_pair(const point_t *before) {
    int a=-1,b=-1;
    for(int i=0;i<10;i++) if(seq.active&(1u<<i)) {
        if(a<0) a=i;
        else if(b<0) b=i;
        else return;
    }
    if(b<0) return;
    point_t l=seq.points[a],r=seq.points[b],mid={(l.x+r.x)/2,(l.y+r.y)/2};
    int dx=l.x+r.x-before[a].x-before[b].x;
    int dy=l.y+r.y-before[a].y-before[b].y;
    if(dx || dy) gesture(2,mid,dx*128,dy*128);
    int start=distance(before[a],before[b]),end=distance(l,r);
    if(start>=4 && end>0 && start!=end) gesture(3,mid,end*256/start,0);
}

void touch_tick(void) {
    uint64_t now=kernel_tic_ms(0);
    if(frame.expected) {
        if(now-last_record>120) touch_abort();
        return;
    }
    if(!seq.active) return;
    if(seq.peer && (seq.peer!=focus || !scene_visible(seq.peer) || wm_modal(seq.peer)!=seq.peer)) {
        touch_abort();
        return;
    }
    if(!seq.moved && !seq.held && !seq.multiple && !seq.blocked && now-seq.began>=550) {
        if(seq.system && !seq.raw && !lock_active() && !native_sleeping() &&
           (seq.title || seq.dock)) {
            seq.blocked=1;
            chrome_touch(0,0,0);
            open_menu(seq.title,seq.dock,seq.origin);
        }
        seq.held=1;
        gesture(1,seq.points[seq.primary],0,0);
    }
}

static void begin(unsigned id,point_t pt) {
    seq.primary=id;
    seq.origin=pt;
    seq.began=kernel_tic_ms(0);
    if(lock_active()) return;
    if(capture_active()) { seq.shot=1; return; }
    seq.system=p17_enabled() && !native_sleeping() && !p17_context_open() &&
        !p17_help_visible() && !wm_overview;
    if(seq.system) {
        if(pt.y<dp(16)) seq.edge=pt.x<desktop_w/2 ? P17_NOTICES:P17_CONTROL;
        if(pt.y>=desktop_h-dp(16)) seq.edge=P17_DOCK;
        seq.dock=p17_dock_at(pt.x,pt.y);
    }
    if(shell_overlay_hit(pt.x,pt.y)) {
        seq.overlay=1;
        seq.editor=focus;
        seq.token=focus ? focus->conn->text_token:0;
        return;
    }
    peer_t *p=hit_test(pt.x,pt.y);
    if(!p) {
        seq.handle=touch_drag_target(pt.x,pt.y);
        if(seq.system && seq.handle) seq.title=p17_hit_title(pt.x,pt.y);
        if(!seq.handle) chrome_touch(pt.x,pt.y,1);
        return;
    }
    if(popup_click(pt.x,pt.y)) { seq.blocked=1; return; }
    set_focus(p);
    if(focus!=p) { seq.blocked=1; return; }
    seq.peer=p;
    seq.raw=p->id[TOUCH]!=0;
    int x=pt.x-p->x,y=pt.y-p->y;
    seq.surface=pointer_surface(p,&x,&y);
}

static void raw_edge(unsigned id,unsigned act,point_t pt) {
    peer_t *p=seq.peer;
    point_t q=local(pt);
    word time=kernel_tic_ms(0),obj=p->id[TOUCH];
    if(act==1) {
        word serial=next_serial();
        queue(p,obj,0,(word[]){serial,time,seq.surface,id,q.x*256,q.y*256},6);
    } else if(act==2) queue(p,obj,2,(word[]){time,id,q.x*256,q.y*256},4);
    else queue(p,obj,1,(word[]){next_serial(),time,id},3);
}

static void emulate(void) {
    point_t pt=seq.points[seq.primary];
    if(lock_active()) {
        if(!seq.active && !seq.multiple && !seq.moved) lock_tap(pt.x,pt.y);
        return;
    }
    if(seq.shot || capture_active()) {
        /* A keyboard cancellation cannot turn an unfinished touch into
         * a press in the client under the old capture overlay. */
        if(!seq.shot || !capture_active() || seq.multiple) seq.blocked=1;
        if(seq.blocked) return;
        if(seq.shot==1) {
            capture_pointer(seq.origin.x,seq.origin.y,1);
            seq.shot=2;
        }
        capture_pointer(pt.x,pt.y,seq.active ? 0:-1);
        return;
    }
    if(!seq.active || seq.moved || seq.multiple) chrome_touch(0,0,0);
    /* A moving edge contact is still eligible for an inward swipe until
     * release, even though the chrome can no longer receive a tap. */
    if(dpi_active() && seq.moved && !seq.peer && !seq.handle &&
       (!seq.edge || !seq.active)) seq.blocked=1;
    if(seq.blocked || seq.multiple) {
        if(seq.drag) {
            seq.drag=0;
            desktop_cancel();
            pointer(MOUSE_STATE_UP,pt);
        }
        return;
    }
    /* Delay a pointer-only client press through release. If a second
     * contact arrives, no synthetic button has reached the application.
     * Decorations remain draggable with continuous feedback. */
    if(seq.active && (!seq.handle || !seq.moved)) return;
    if(seq.overlay && (seq.moved || focus!=seq.editor ||
       (focus && seq.token!=focus->conn->text_token))) return;
    if(!seq.drag) {
        if(shell_overlay_hit(seq.origin.x,seq.origin.y)!=seq.overlay ||
           hit_test(seq.origin.x,seq.origin.y)!=seq.peer) { seq.blocked=1; return; }
        seq.drag=1;
        pointer(MOUSE_STATE_DOWN,seq.origin);
    }
    if(seq.moved) pointer(MOUSE_STATE_DRAG,pt);
    if(!seq.active && seq.drag) {
        seq.drag=0;
        pointer(MOUSE_STATE_UP,pt);
    }
}

/* An application owns one or two fingers until a third joins within
 * 320 ms, before a drag/hold or significant pair movement. Cancel once
 * before any third contact reaches the client. Keep eating edges through
 * the last up, including a rejected fourth finger or a short swipe. */
static void claim(void) {
    if(seq.raw) {
        queue(seq.peer,seq.peer->id[TOUCH],4,NULL,0);
        seq.raw=0;
        klog("P17_TOUCH_CANCEL\n");
    }
    seq.peer=seq.editor=seq.title=NULL;
    seq.claimed=seq.blocked=1;
    chrome_touch(0,0,0);
}

static int swipe(point_t start,point_t end,int minimum) {
    int dx=end.x-start.x,dy=end.y-start.y;
    if(abs(dx)>=dp(minimum) && abs(dx)>2*abs(dy))
        return dx<0 ? P17_NEXT:P17_PREV;
    if(abs(dy)>=dp(minimum) && abs(dy)>2*abs(dx))
        return dy<0 ? P17_OVERVIEW:P17_SHOW_DESKTOP;
    return 0;
}

static int recognize(unsigned previous) {
    if(!seq.system || seq.drag || seq.held || lock_active() || native_sleeping()) return 0;
    if(seq.trio) {
        if(seq.active==seq.trio) return 0;
        unsigned mask=seq.trio;
        seq.trio=0;
        if((seq.active&~mask) || last_record-seq.began>1250) return 0;
        int op=0;
        for(int i=0;i<10;i++) if(mask&(1u<<i)) {
            int dir=swipe(seq.start[i],seq.points[i],48);
            if(!dir || (op && op!=dir)) return 0;
            op=dir;
        }
        return op;
    }
    if(seq.blocked) return 0;
    if(seq.multiple) {
        if(last_record-seq.began>320 || (previous&~seq.active)) seq.system=0;
        int count=0;
        for(int i=0;i<10;i++) if(seq.active&(1u<<i)) {
            if(distance(seq.start[i],seq.points[i])>dp(16)) seq.system=0;
            count++;
        }
        if(count>3) seq.system=0;
        if(seq.system && count==3) {
            seq.trio=seq.active;
            claim();
        }
        return 0;
    }
    if(seq.edge && !seq.active && last_record-seq.began<=900) {
        int dir=swipe(seq.origin,seq.points[seq.primary],48);
        if(dir==(seq.edge==P17_DOCK ? P17_OVERVIEW:P17_SHOW_DESKTOP)) {
            claim();
            return seq.edge;
        }
    }
    return 0;
}

void touch_feed(gk_record_t r) {
    last_record=kernel_tic_ms(0);
    int result=gk_push(&frame,r);
    if(result<0) { cancel(); return; }
    if(!result) return;
    unsigned previous=seq.active;
    point_t old[10];
    memcpy(old,seq.points,sizeof(old));
    if(!previous) {
        gk_record_t first=frame.events[0];
        begin(first.state&255,(point_t){first.x,first.y});
    }
    for(unsigned i=0;i<frame.count;i++) {
        gk_record_t e=frame.events[i];
        unsigned id=e.state&255,act=(e.state>>8)&127;
        point_t pt={e.x,e.y};
        seq.points[id]=pt;
        if(act==1) {
            if(previous || seq.active) seq.multiple=1;
            seq.active|=1u<<id;
            seq.start[id]=pt;
        }
        if(act==3) seq.active&=~(1u<<id);
        if(abs(pt.x-seq.origin.x)>touch_dp(8) || abs(pt.y-seq.origin.y)>touch_dp(8)) seq.moved=1;
    }
    int action=recognize(previous);
    if(action) {
        klog("P17_TOUCH action=%d\n",action);
        p17_action(action);
    }
    if(seq.claimed) {
        if(!seq.active) seq=(sequence_t){0};
        return;
    }
    if(seq.raw) {
        for(unsigned i=0;i<frame.count;i++) {
            unsigned state=frame.events[i].state,id=state&255;
            raw_edge(id,(state>>8)&127,seq.points[id]);
        }
        if(previous==seq.active && seq.multiple) update_pair(old);
        queue(seq.peer,seq.peer->id[TOUCH],3,NULL,0);
    } else emulate();
    if(!seq.active) seq=(sequence_t){0};
}
