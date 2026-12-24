#include "state.h"
#include "desktop-api.h"
#include "shell.h"
#include "native.h"
#include "lock.h"
#include "resident.h"
#include "shortcuts.h"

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

static int publish_theme(peer_t *p,word nonce) {
    word data[1+sizeof(ew_theme_t)/sizeof(word)];
    data[0]=nonce;
    ew_theme_t palette=*theme_current();
    if(nonce==EW_MOTION_WATCH && p->conn->owner->theme_nonce==nonce && theme_reduced())
        palette.shadow|=EW_MOTION_FLAG;
    memcpy(data+1,&palette,sizeof(palette));
    return queue(p,p->id[EW_TEXT],DESK_STATE,data,sizeof(data)/sizeof(word));
}

int desktop_request(peer_t *p,const word *a,unsigned n) {
    if(!native_mode || n<3 || !a[0]) return -1;
    if(n!=(a[1]==DESK_RENAME ? 3+SPACE_NAME/4:3)) return -1;
    word nonce=a[0], op=a[1], app=a[2];
    connection_t *link=p->conn->owner;
    int accepted=0;
    switch(op) {
    case DESK_THEME_WATCH:
        /* Piggyback on the application's existing socket. Subscribing does
         * not grant a longer handshake or reserve another desktop slot. */
        if(app) break;
        link->theme_nonce=nonce;
        link->theme_revision=0;
        if(blocked()) return 0;
        link->theme_revision=theme_revision();
        return publish_theme(p,nonce);
    case DESK_THEME_INFO:
        if(!blocked() && !app) return publish_theme(p,nonce);
        break;
    case DESK_THEME_PREVIEW: case DESK_THEME_APPLY:
    case DESK_THEME_CANCEL: case DESK_THEME_RELOAD:
        if(!blocked()) accepted=theme_action(op,app);
        break;
    case DESK_KEYS: {
        if(blocked() || app || !p17_enabled()) break;
        keymap_t keys;
        p17_bindings(&keys);
        word data[1+sizeof(keys)/sizeof(word)];
        data[0]=nonce;
        memcpy(data+1,&keys,sizeof(keys));
        return queue(p,p->id[EW_TEXT],DESK_STATE,data,sizeof(data)/sizeof(word));
    }
    case DESK_ACTION:
        if(!blocked() && app<P17_ACTION_LIMIT) accepted=p17_action(app);
        break;
    case DESK_MODULES:
        if(!blocked() && !app)
            return queue(p,p->id[EW_TEXT],DESK_STATE,
                         (word[]){nonce,resident_requested(),resident_active()},3);
        break;
    case DESK_MODULE:
        if(!blocked() && app<512) accepted=resident_control(app&255,app>>8);
        break;
    case DESK_SPACES_INFO: {
        if(blocked() || app) break;
        space_prefs_t prefs;
        shell_space_info(&prefs);
        word data[1+sizeof(prefs)/sizeof(word)];
        data[0]=nonce;
        memcpy(data+1,&prefs,sizeof(prefs));
        return queue(p,p->id[EW_TEXT],DESK_STATE,data,sizeof(data)/sizeof(word));
    }
    case DESK_LAYOUT: case DESK_SPACES: case DESK_SWITCH: case DESK_MOVE:
    case DESK_DIRECTION: case DESK_SWAP: case DESK_STEP: case DESK_FLOAT:
    case DESK_ASSIGN: case DESK_RENAME:
        if(!blocked()) accepted=shell_space_action(op,app,op==DESK_RENAME ? (const char*)(a+3):NULL);
        break;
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
        if(c->fd<0) continue;
        if(c->theme_nonce) {
            if(blocked()) c->theme_revision=0;
            else if(!c->queued && c->theme_revision!=theme_revision() &&
                    !publish_theme(&c->peer,c->theme_nonce))
                c->theme_revision=theme_revision();
        }
        if(!c->desktop_nonce || c->queued) continue;
        if(!fresh) { refresh(); fresh=1; }
        if(c->desktop_revision==current.revision) continue;
        if(!publish(&c->peer,c->desktop_nonce)) c->desktop_revision=current.revision;
    }
}
#endif
