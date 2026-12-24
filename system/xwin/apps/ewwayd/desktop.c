#include "state.h"
#include "desktop-api.h"
#include "shell.h"
#include "native.h"
#include "lock.h"

#ifndef EWWAYD_LEGACY
/* Existing single-session sockets have no SO_PEERCRED. Expose only fixed
 * user actions and non-sensitive state. No PIDs, file names, commands,
 * input or privileged panel operations travel over this channel. */
static desktop_state_t current;
static word revision;
static int blocked(void) {
    return lock_active() || native_sleeping();
}

static void refresh(void) {
    desktop_state_t next={0};
    if(!blocked()) {
        shell_snapshot(&next);
        next.revision=current.revision;
        if(!next.revision || memcmp(&current,&next,sizeof(next))) {
            if(!++revision) revision=1;
            next.revision=revision;
        }
    }
    current=next;
}

static int publish(peer_t *p,word nonce) {
    word data[1+sizeof(current)/sizeof(word)];
    data[0]=nonce;
    memcpy(data+1,&current,sizeof(current));
    return queue(p,p->id[EW_TEXT],DESK_STATE,data,sizeof(data)/sizeof(word));
}

int desktop_request(peer_t *p,const word *a,unsigned n) {
    if(!native_mode || n!=3 || !a[0]) return -1;
    word nonce=a[0], op=a[1], app=a[2];
    connection_t *link=p->conn->owner;
    int accepted=0;
    switch(op) {
    case DESK_LIST:
    case DESK_WATCH:
        if(app) return -1;
        if(op==DESK_WATCH) {
            /* Reserve capacity for regular applications and recovery. */
            unsigned others=0;
            for(int i=0;i<LINKS;i++)
                if(links+i!=link && links[i].desktop_nonce) others++;
            if(others>=4) break;
            link->desktop_nonce=nonce;
            link->handshake=0;
        }
        refresh();
        if(link->desktop_nonce==nonce) link->desktop_revision=current.revision;
        return publish(p,nonce);
#define DESK_CASE(name, code, verb) case DESK_##name:
    DESK_ACTIONS(DESK_CASE)
#undef DESK_CASE
        if(!blocked() && app && app<=DESK_APPS) accepted=shell_action(op,app);
        break;
    }
    return queue(p,p->id[EW_TEXT],DESK_CONTROL,(word[]){nonce,op,!!accepted},3);
}

/* Coalesce intermediate changes, keeping at most one outstanding snapshot.
 * Each accepted update is self-contained, including after a reconnect. */
void desktop_publish(void) {
    int fresh=0;
    for(int i=0;i<LINKS;i++) {
        connection_t *c=links+i;
        if(c->fd<0 || !c->desktop_nonce || c->queued) continue;
        if(!fresh) { refresh(); fresh=1; }
        if(c->desktop_revision==current.revision) continue;
        if(!publish(&c->peer,c->desktop_nonce)) c->desktop_revision=current.revision;
    }
}
#endif
