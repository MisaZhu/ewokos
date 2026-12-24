#include "p17.h"
#include "productivity.h"
#include "dpi.h"
#include "lock.h"
#include "state.h"
#include "native.h"
#include "shell.h"
#include "desktop-api.h"
#include <ewoksys/proc.h>

#include <ewoksys/kernel_tic.h>

/* Source objects belong to a socket, never to the currently focused window.
 * Keep MIME names stable until destruction; an offer carries no authority
 * once its selection or pointer destination changes. */
enum { SOURCES=8, TYPES=8, TYPE_SIZE=128 };
typedef struct {
    peer_t *link;
    word id,actions;
    int used,action_set;
    unsigned count;
    char type[TYPES][TYPE_SIZE];
} source_t;
static source_t sources[LINKS][SOURCES],*owner;
static struct {
    source_t *source;
    peer_t *origin,*target,*icon;
    word start,surface,offer,serial,actions,preferred,action;
    int x,y,accepted,dropped,requested;
    uint64_t deadline;
} drag;
clip_store_t text_store;

static const char *get_string(const word *a,unsigned n,unsigned max) {
    if(!n || !a[0] || a[0]>max || padded_words(a[0])+1!=n) return NULL;
    const char *s=(const char*)(a+1);
    if(s[a[0]-1] || strlen(s)!=a[0]-1) return NULL;
    return s;
}

static int send_text(peer_t *p,word id,unsigned op,const char *text) {
    word args[513]={0};
    size_t bytes=strlen(text)+1;
    if(bytes>CLIP_BYTES) return -1;
    args[0]=bytes;
    memcpy(args+1,text,bytes);
    return queue(p,id,op,args,1+padded_words(bytes));
}

/* Reject truncated sequences, overlong encodings, UTF-16 surrogates and
 * code points beyond U+10FFFF before storing text from another client. */
static int valid_utf8(const char *str) {
    const unsigned char *s=(const unsigned char*)str;
    while(*s) {
        unsigned c=*s++;
        if(c<128) continue;
        if(c<0xc2 || c>0xf4) return 0;
        unsigned extra=c<0xe0 ? 1:c<0xf0 ? 2:3;
        if((c==0xe0 && *s<0xa0) || (c==0xed && *s>=0xa0) ||
           (c==0xf0 && *s<0x90) || (c==0xf4 && *s>=0x90)) return 0;
        while(extra--) if((*s++&0xc0)!=0x80) return 0;
    }
    return 1;
}

int text_enabled(peer_t *p) {
    return p && p==focus && p->conn->pixels &&
        (p->id[EW_INPUT] ? p->conn->text_token!=0:p->id[EW_TEXT]!=0);
}

/* Every queued event identifies both the surface and its edit context.
 * Receivers discard stale tokens even when the same surface is refocused. */
static int tagged(peer_t *p,unsigned op,const char *s) {
    size_t bytes=strlen(s)+1;
    if(!p->conn->text_token || bytes>CLIP_BYTES) return -1;
    word args[515]={p->id[SURFACE],p->conn->text_token,bytes};
    memcpy(args+3,s,bytes);
    return queue(p,p->id[EW_INPUT],op,args,3+padded_words(bytes));
}

static int ime(peer_t *p,unsigned op,const char *s) {
    if(!text_enabled(p) || !s || !valid_utf8(s)) return -1;
    if(p->id[EW_INPUT]) return tagged(p,op,s);
    return send_text(p,p->id[EW_TEXT],op+1,s);
}
int text_commit(peer_t *p,const char *s) { return ime(p,0,s); }
int text_preedit(peer_t *p,const char *s) { return ime(p,1,s); }
int text_action(peer_t *p,unsigned code) {
    if(!text_enabled(p) || !p->id[EW_INPUT] || (code!=14 && code!=28)) return -1;
    return queue(p,p->id[EW_INPUT],3,(word[]){p->id[SURFACE],p->conn->text_token,code},3);
}

static int v3(peer_t *p) { return p->conn->owner->version[DATA_MANAGER]>=3; }

static int advertised(source_t *s,const char *name) {
    if(s && name) for(unsigned i=0;i<s->count;i++)
        if(!strcmp(name,s->type[i])) return i+1;
    return 0;
}

static word announce(peer_t *p,source_t *s) {
    connection_t *c=p->conn->owner;
    for(unsigned i=0;i<8;i++) if(!c->offers[i]) {
        word id=c->offers[i]=0xff000000u+i;
        queue(p,p->id[DATA_DEVICE],0,&id,1);
        for(unsigned j=0;j<s->count;j++) send_text(p,id,0,s->type[j]);
        return id;
    }
    return 0;
}

static void notify_selection(peer_t *p) {
    if(!p || !p->id[DATA_DEVICE] || lock_active()) return;
    connection_t *c=p->conn->owner;
    c->offered=owner ? announce(p,owner):0;
    queue(p,p->id[DATA_DEVICE],5,&c->offered,1);
}

void selection_focus(peer_t *old,peer_t *now) {
    if(old) {
        if(old->conn->text_token) {
            tagged(old,1,"");
            old->conn->text_token=0;
        }
        old->conn->owner->selection_serial=0;
        old->conn->owner->offered=0;
    }
    notify_selection(now);
}

static void leave_target(void) {
    if(drag.target && !drag.dropped)
        queue(drag.target,drag.target->id[DATA_DEVICE],2,NULL,0);
    drag.target=NULL;
    drag.surface=drag.offer=drag.action=drag.accepted=drag.requested=0;
}

static void end_drag(int success) {
    source_t *s=drag.source;
    image_damage(drag.icon);
    leave_target();
    if(s && (!success || v3(s->link))) queue(s->link,s->id,success ? 4:2,NULL,0);
    memset(&drag,0,sizeof(drag));
}

int drag_active(void) { return drag.origin && !drag.dropped; }
peer_t *drag_image(void) { return drag_active() ? drag.icon:NULL; }
void image_damage(peer_t *p) {
    if(p && p==drag_image() && p->conn->sprite)
        scene_damage((grect_t){p->x+p->conn->off_x,p->y+p->conn->off_y,p->w,p->h});
}
void drag_cancel(void) { if(drag.origin) end_drag(0); }
void drag_tick(uint64_t now) {
    if(drag.origin && (lock_active() || now>=drag.deadline)) drag_cancel();
}

void drag_unmap(peer_t *p,word surface) {
    if(p==drag.icon) { image_damage(p); drag.icon=NULL; }
    if((drag.origin==p && (!surface || surface==drag.start)) ||
       (drag.target==p && (!surface || surface==drag.surface))) drag_cancel();
}

void selection_drop(peer_t *p) {
    if(drag.origin && drag.origin->conn->owner==p->conn) {
        drag.source=NULL;
        drag_cancel();
    }
    if(drag.target && drag.target->conn->owner==p->conn) drag_cancel();
    if(owner && owner->link==p) {
        owner=NULL;
        if(focus && focus->conn->owner!=p->conn) notify_selection(focus);
    }
    memset(sources[p->conn-links],0,sizeof(sources[0]));
}

/* Only negotiate COPY or MOVE. Never interpret ASK as permission to move. */
static void choose_action(void) {
    source_t *s=drag.source;
    word mask=drag.actions&s->actions&3;
    word action=mask&drag.preferred ? drag.preferred:mask&1 ? 1:mask&2;
    if(action==drag.action) return;
    drag.action=action;
    if(v3(s->link)) queue(s->link,s->id,5,&action,1);
    if(v3(drag.target)) queue(drag.target,drag.offer,2,&action,1);
}

void drag_motion(int x,int y,int up) {
    if(!drag_active()) return;
    if(lock_active()) { drag_cancel(); return; }
    if(drag.icon && (drag.icon->x!=x || drag.icon->y!=y)) {
        image_damage(drag.icon);
        drag.icon->x=x;
        drag.icon->y=y;
        image_damage(drag.icon);
    }
    peer_t *p=hit_test(x,y);
    source_t *s=drag.source;
    if(p && (!p->id[DATA_DEVICE] || (!s && p->conn->owner!=drag.origin->conn->owner))) p=NULL;
    int u=p ? x-p->x:0,v=p ? y-p->y:0;
    word surface=p ? pointer_surface(p,&u,&v):0;
    if(p!=drag.target || surface!=drag.surface) {
        leave_target();
        if(p) {
            if(s && !(drag.offer=announce(p,s))) { drag_cancel(); return; }
            drag.target=p;
            drag.surface=surface;
            drag.serial=next_serial();
            drag.x=u; drag.y=v;
            drag.actions=v3(p) ? 0:1;
            drag.preferred=0;
            if(s && v3(p)) queue(p,drag.offer,1,&s->actions,1);
            queue(p,p->id[DATA_DEVICE],1,(word[]){drag.serial,surface,u*256,v*256,drag.offer},5);
            if(s) choose_action();
        }
    } else if(p && (u!=drag.x || v!=drag.y)) {
        drag.x=u; drag.y=v;
        queue(p,p->id[DATA_DEVICE],3,(word[]){kernel_tic_ms(0),u*256,v*256},3);
    }
    if(!up) return;
    if(!p || (s && (!drag.offer || !drag.action || (!drag.accepted && v3(p))))) {
        drag_cancel();
        return;
    }
    queue(p,p->id[DATA_DEVICE],4,NULL,0);
    if(s && v3(s->link)) queue(s->link,s->id,3,NULL,0);
    image_damage(drag.icon);
    drag.dropped=1;
    drag.deadline=kernel_tic_ms(0)+15000;
    if(!s) end_drag(1);
}

/* A receiver can send many accept/action changes in a single read. Reserve
 * space for cancellation and reject that receiver before filling the
 * unrelated source's queue. */
static int feedback_room(source_t *s) {
    connection_t *c=s->link->conn;
    return c->queued+TYPE_SIZE+32<=sizeof(c->output);
}

static int offer_request(peer_t *p,word id,unsigned op,const word *a,unsigned n) {
    connection_t *c=p->conn;
    int current=drag.offer==id && drag.target && drag.target->conn->owner==c;
    if(op==2 && !n) {
        if(c->offered==id) c->offered=0;
        if(current) {
            if(drag.dropped) end_drag(!v3(p) && drag.requested);
            else drag.offer=drag.accepted=0;
        }
        c->offers[id-0xff000000u]=0;
        return 0;
    }
    if(op==0) {
        if(n<2) return -1;
        const char *mime=get_string(a+1,n-1,TYPE_SIZE);
        if(!mime && (a[1] || n!=2)) return -1;
        if(!current || drag.dropped || lock_active() || drag.serial!=a[0]) return 0;
        source_t *s=drag.source;
        int accepted=advertised(s,mime);
        if(accepted==drag.accepted) return 0;
        if(!feedback_room(s)) return -1;
        drag.accepted=accepted;
        if(drag.accepted) send_text(s->link,s->id,0,mime);
        else queue(s->link,s->id,0,(word[]){0},1);
        return 0;
    }
    if(op==4 && v3(p)) {
        if(n!=2 || (a[0]&~7u) || (a[1]&~a[0]) || (a[1]&(a[1]-1))) return -1;
        if(current && !drag.dropped && !lock_active()) {
            if(!feedback_room(drag.source)) return -1;
            drag.actions=a[0];
            drag.preferred=a[1];
            choose_action();
        }
        return 0;
    }
    if(op==3 && v3(p) && !n) {
        if(!current) return 0;
        if(!drag.dropped || !drag.accepted || !drag.action || lock_active()) return -1;
        end_drag(1);
        return 0;
    }
    if(op!=1 || c->received<0) return -1;
    const char *mime=get_string(a,n,TYPE_SIZE);
    if(!mime) return -1;
    int fd=c->received;
    c->received=-1;
    source_t *s=current ? drag.source:
        focus && focus->conn->owner==c && id==c->offered ? owner:NULL;
    if(lock_active() || !advertised(s,mime)) {
        close(fd);
        return 0;
    }
    connection_t *from=s->link->conn;
    if(from->nfd>=OUTPUT_FDS || from->queued+32+n*4>sizeof(from->output)) {
        close(fd);
        session_trace("selection_full",c);
        klog("EWWAYD_SELECTION_OVERLOAD\n");
        return -1;
    }
    if(current) drag.requested=1;
    queue_fd(s->link,s->id,1,a,n,fd);
    return 0;
}

static source_t *find_source(connection_t *c,word id) {
    for(unsigned i=0;i<SOURCES;i++) if(c->sources[i]==id) return &sources[c-links][i];
    return NULL;
}

static int source_request(peer_t *p,word id,unsigned op,const word *a,unsigned n) {
    connection_t *c=p->conn;
    source_t *s=find_source(c,id);
    if(!s) return -1;
    if(op==1 && !n) {
        if(owner==s) { owner=NULL; notify_selection(focus); }
        if(drag.source==s) { drag.source=NULL; drag_cancel(); }
        *s=(source_t){0};
        return remove_id(p,&c->sources[s-sources[c-links]]);
    }
    if(s->used) return -1;
    if(op==2 && n==1 && v3(p) && !s->action_set && !(a[0]&~7u)) {
        s->action_set=1;
        s->actions=a[0];
        return 0;
    }
    const char *name=get_string(a,n,TYPE_SIZE);
    if(op || !name || !*name || !valid_utf8(name)) return -1;
    if(advertised(s,name)) return 0;
    if(s->count>=TYPES) return -1;
    memcpy(s->type[s->count++],name,a[0]);
    return 0;
}

int selection_request(peer_t *p,unsigned kind,word id,unsigned op,const word *a,unsigned n) {
    connection_t *c=p->conn;
    int focused=!lock_active() && focus && focus->conn->owner==c;
#ifndef EWWAYD_LEGACY
    if(native_mode && native_sleeping()) focused=0;
#endif
    if(kind==DATA_OFFER) return offer_request(p,id,op,a,n);
    if(kind==EW_INPUT) {
        if(op>1 || n!=2 || !a[0]) return -1;
        /* Focus can change while a request is in flight. Never retarget it. */
        if(!focused || focus->id[SURFACE]!=a[0] || !focus->conn->pixels) return 0;
        connection_t *target=focus->conn;
        if(op==1) {
            if(!a[1] || target->text_token!=a[1]) return 0;
            return tagged(focus,2,text_store.current);
        }
        if(target->text_token!=a[1]) {
            if(target->text_token) tagged(focus,1,"");
            shell_text_reset();
            target->text_token=a[1];
        }
        return 0;
    }
    if(kind==EW_TEXT) {
#ifndef EWWAYD_LEGACY
        if(op==DESK_PREFS) return shell_preferences(p,a,n);
        if(op==DESK_CONTROL) return desktop_request(p,a,n);
#endif
        if(op==4 || op==5) return shell_settings(p,op,a,n);
        /* Read-only liveness query. No process control requests are exposed. */
        if(op==2 && n==1 && native_mode) {
            int pid=getpid();
            return queue(p,p->id[EW_TEXT],3,(word[]){a[0],pid,proc_get_uuid(pid)},3);
        }
        if(op==3 && n==2 && native_mode) {
            int accepted=0;
#ifndef EWWAYD_LEGACY
            if(a[1]==DPI_QUERY) accepted=EW_DPI_STATE;
            else if(a[1]==DISPLAY_WAKE || (a[1]==DISPLAY_SLEEP && !lock_active())) {
                native_standby(a[1]==DISPLAY_SLEEP);
                accepted=1;
            } else if(!native_sleeping())
#endif
                accepted=lock_active() ? 0:shell_request(a[1]);
            return queue(p,p->id[EW_TEXT],4,(word[]){a[0],accepted,a[1]},3);
        }
        if(op==1 && !n)
            return send_text(p,p->id[EW_TEXT],0,focused ? text_store.current:"");
        const char *s=get_string(a,n,CLIP_BYTES);
        if(op || !s || !valid_utf8(s)) return -1;
        if(focused) clip_put(&text_store,s,p17_enabled() ? c->app:0);
        return 0;
    }
    if(kind==DATA_MANAGER) {
        if(!op && n==1 && object_available(p,a[0])) {
            source_t *s=find_source(c,0);
            if(!s) return -1;
            *s=(source_t){.link=p,.id=a[0],.actions=1};
            c->sources[s-sources[c-links]]=a[0];
            return 0;
        }
        if(op!=1 || n!=2 || !a[1] || a[1]!=p->id[SEAT] || create(p,DATA_DEVICE,a[0]))
            return -1;
        if(focused) notify_selection(p);
        return 0;
    }
    if(kind==DATA_SOURCE) return source_request(p,id,op,a,n);
    if(kind!=DATA_DEVICE) return -1;
    if(op==2 && !n && c->version[DATA_MANAGER]>=2) {
        if((drag.origin && drag.origin->conn->owner==c) ||
           (drag.target && drag.target->conn->owner==c)) drag_cancel();
        c->offered=0;
        return remove_id(p,&p->id[DATA_DEVICE]);
    }
    if(!n) return -1;
    source_t *s=a[0] ? find_source(c,a[0]):NULL;
    if(a[0] && (!s || !s->count || s->used)) return -1;
    if(op==1 && n==2) {
        if(!focused || !a[1] || a[1]!=c->selection_serial) return 0;
        if(s && s->action_set) return -1;
        if(owner) queue(owner->link,owner->id,2,NULL,0);
        owner=s;
        if(owner) owner->used=1;
        notify_selection(p);
        return 0;
    }
    if(!op && n==4) {
        if(!focused || drag_active()) return 0;
        peer_t *origin=input_drag_origin(p,a[1],a[3]);
        if(!origin) return 0;
        drag_cancel();
        if(a[2]) {
            drag.icon=auxiliary(p,a[2],ROLE_DRAG);
            if(!drag.icon) return -1;
        }
        drag.origin=origin;
        image_damage(drag.icon);
        drag.start=a[1];
        drag.source=s;
        if(s) s->used=1;
        drag.deadline=kernel_tic_ms(0)+60000;
        return 0;
    }
    return -1;
}
