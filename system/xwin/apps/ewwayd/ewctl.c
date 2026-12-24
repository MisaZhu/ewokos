#include "desktop-client.h"
#include <stdio.h>

#define ENTRY(key,...) [EW_APP_##key]=EW_APP_ID(key),
static const char *const ids[DESK_APPS+1]={ EW_APPS(ENTRY) };
#undef ENTRY
#define VERB(name,code,verb) {verb,DESK_##name},
static const struct { const char *name; unsigned op; } verbs[]={ DESK_ACTIONS(VERB) };
#undef VERB

static void print_order(const char *label,const unsigned *items,unsigned n) {
    printf("%s",label);
    for(unsigned i=0;i<n;i++) if(items[i] && items[i]<=DESK_APPS)
        printf(" %s",ids[items[i]]);
    printf("\n");
}

static void show(const desktop_state_t *s) {
    if(!s->revision) {
        printf("EWCTL unavailable\n");
        return;
    }
    printf("EWCTL revision=%u workspace=%u dark=%u dpi=%u\n",
           s->revision,s->workspace+1,s->dark,s->dpi);
    for(unsigned i=0;i<DESK_APPS;i++) {
        unsigned mask=1u<<i;
        if(!(s->available&mask)) continue;
        printf("%s pinned=%u running=%u starting=%u windows=%u focused=%u\n",
               ids[i+1],!!(s->pinned&mask),!!(s->running&mask),
               !!(s->starting&mask),s->windows[i],s->focused==i+1);
    }
    print_order("dock",s->dock,DESK_APPS);
    print_order("recent",s->recent,DESK_RECENTS);
}

int main(int argc,char **argv) {
    desktop_state_t s;
    if(argc==2 && !strcmp(argv[1],"list")) {
        if(desktop_call(DESK_LIST,0,&s)!=1) {
            printf("EWCTL no desktop reply\n");
            return 1;
        }
        show(&s);
        return s.revision ? 0:1;
    }
    if(argc==2 && !strcmp(argv[1],"watch")) {
        static desktop_client_t client;
        int disconnected=0;
        for(;;) {
            int rc=desktop_poll(&client,&s);
            if(rc>0) { show(&s); disconnected=0; }
            if(rc<0 && !disconnected) {
                printf("EWCTL disconnected, retrying\n");
                disconnected=1;
            }
            usleep(rc<0 ? 500000:50000);
        }
    }
    if(argc==3) {
        for(unsigned v=0;v<sizeof(verbs)/sizeof(*verbs);v++) {
            if(strcmp(argv[1],verbs[v].name)) continue;
            for(unsigned id=1;id<=DESK_APPS;id++) {
                if(strcmp(argv[2],ids[id]) && strcmp(argv[2],strrchr(ids[id],'.')+1)) continue;
                int rc=desktop_action(verbs[v].op,id);
                printf("EWCTL %s %s %s\n",verbs[v].name,ids[id],
                       rc<0 ? "no-reply":rc ? "accepted":"rejected");
                return rc==1 ? 0:1;
            }
        }
    }
    printf("usage: ewctl list | watch | {launch|focus|new-window|pin|unpin} APP\n");
    return 2;
}
