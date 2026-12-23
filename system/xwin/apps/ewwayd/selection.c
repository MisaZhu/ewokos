#include "state.h"
#include "shell.h"
#include <ewoksys/proc.h>

/* wl_data_device v1: one MIME type and source per client. The guest accepts
 * fixed-size memfds as SCM_RIGHTS, not ordinary pipe ends. The transport for
 * ew_text_v1 is independent and useful for small, persistent UTF-8 snippets. */
static peer_t *owner;
static char clipboard[2048];

static const char *get_string(const word *a,unsigned n,unsigned max) {
    if(!n || !a[0] || a[0]>max || padded_words(a[0])+1!=n) return NULL;
    const char *s=(const char*)(a+1);
    if(s[a[0]-1] || strlen(s)!=a[0]-1) return NULL;
    return s;
}

static int send_text(peer_t *p,word id,unsigned op,const char *text) {
    word args[513]={0};
    size_t bytes=strlen(text)+1;
    if(bytes>sizeof(clipboard)) return -1;
    args[0]=bytes;
    memcpy(args+1,text,bytes);
    return queue(p,id,op,args,1+padded_words(bytes));
}

static int ime(peer_t *p,unsigned op,const char *s) {
    if(!p || p!=focus || !p->id[EW_TEXT] || !s) return -1;
    return send_text(p,p->id[EW_TEXT],op,s);
}
int text_commit(peer_t *p,const char *s) { return ime(p,1,s); }
int text_preedit(peer_t *p,const char *s) { return ime(p,2,s); }

static void notify_selection(peer_t *p) {
    if(!p || !p->id[DATA_DEVICE]) return;
    connection_t *c=p->conn->owner;
    c->offered=0;
    if(owner) {
        /* Old offers can still receive destroy after a focus change. Server
         * ids are reusable only once the client destroys its proxy. */
        for(unsigned i=0;i<8;i++) if(!c->offers[i]) {
            c->offered=c->offers[i]=0xff000000u+i;
            queue(p,p->id[DATA_DEVICE],0,&c->offered,1);
            send_text(p,c->offered,0,owner->conn->mime);
            break;
        }
    }
    queue(p,p->id[DATA_DEVICE],5,&c->offered,1);
}

void selection_focus(peer_t *old,peer_t *now) {
    if(old) {
        old->conn->owner->selection_serial=0;
        old->conn->owner->offered=0;
    }
    notify_selection(now);
}

void selection_drop(peer_t *p) {
    if(owner!=p) return;
    owner=NULL;
    /* A focused owner may also be the recipient of its own offer. */
    notify_selection(focus);
}

static int offer_request(peer_t *p,word id,unsigned op,const word *a,unsigned n) {
    connection_t *c=p->conn;
    if(op==2 && !n) {
        if(c->offered==id) c->offered=0;
        c->offers[id-0xff000000u]=0;
        return 0;
    }
    if(!op && n>=2) return 0; /* accept only matters during drag-and-drop */
    if(op!=1 || c->received<0) return -1;
    const char *mime=get_string(a,n,sizeof(c->mime));
    if(!mime) return -1;
    int fd=c->received;
    c->received=-1;
    if(!focus || focus->conn->owner!=c || id!=c->offered || !owner || strcmp(mime,owner->conn->mime)) {
        close(fd);
        return 0;
    }
    if(owner->conn->nfd>=OUTPUT_FDS || owner->conn->queued+8+n*4>sizeof(owner->conn->output)) {
        close(fd);
        session_trace("selection_full",c);
        klog("EWWAYD_SELECTION_OVERLOAD\n");
        return -1; /* Disconnect the requesting peer, never the selection owner. */
    }
    queue_fd(owner,owner->id[DATA_SOURCE],1,a,n,fd);
    return 0;
}

int selection_request(peer_t *p,unsigned kind,unsigned op,const word *a,unsigned n) {
    connection_t *c=p->conn;
    int focused=focus && focus->conn->owner==c;
    if(kind>=0xff000000u && kind<0xff000008u) return offer_request(p,kind,op,a,n);
    if(kind==EW_TEXT) {
        /* Read-only liveness query. No process control requests are exposed. */
        if(op==2 && n==1 && native_mode) {
            int pid=getpid();
            return queue(p,p->id[EW_TEXT],3,(word[]){a[0],pid,proc_get_uuid(pid)},3);
        }
        if(op==3 && n==2 && native_mode) {
            int accepted=shell_request(a[1]);
            return queue(p,p->id[EW_TEXT],4,(word[]){a[0],accepted,a[1]},3);
        }
        if(op==1 && !n)
            return send_text(p,p->id[EW_TEXT],0,focused ? clipboard:"");
        const char *s=get_string(a,n,sizeof(clipboard));
        if(op || !s) return -1;
        if(focused) memcpy(clipboard,s,a[0]);
        return 0;
    }
    if(kind==DATA_MANAGER) {
        if(!op && n==1) return create(p,DATA_SOURCE,a[0]);
        if(op!=1 || n!=2 || !a[1] || a[1]!=p->id[SEAT] || create(p,DATA_DEVICE,a[0]))
            return -1;
        if(focused) notify_selection(p);
        return 0;
    }
    if(kind==DATA_SOURCE) {
        if(op==1 && !n) {
            selection_drop(p);
            c->mime[0]=0;
            c->source_used=0;
            return remove_id(p,&p->id[DATA_SOURCE]);
        }
        const char *s=get_string(a,n,sizeof(c->mime));
        if(op || !s || !*s || c->source_used) return -1;
        if(!c->mime[0]) memcpy(c->mime,s,a[0]);
        return 0;
    }
    if(kind==DATA_DEVICE && op==1 && n==2) {
        if(!focused || !a[1] || a[1]!=c->selection_serial) return 0;
        if(a[0] && (a[0]!=p->id[DATA_SOURCE] || !*c->mime || c->source_used)) return -1;
        if(owner) queue(owner,owner->id[DATA_SOURCE],2,NULL,0);
        owner=a[0] ? p:NULL;
        if(owner) c->source_used=1;
        notify_selection(p);
        return 0;
    }
    return -1;
}
