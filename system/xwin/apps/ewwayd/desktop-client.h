#pragma once
#include "desktop-api.h"
#include "wire.h"
#include <ewoksys/kernel_tic.h>
#include <fcntl.h>

/* Zero-initialize before first use. fd+1 lets descriptor 0 work too.
 * One private stream per subscription; never read the application's
 * window socket or replay an action after ambiguous delivery. */
typedef struct {
    int handle;
    word nonce,op,used;
    uint64_t deadline;
    word data[512];
} desktop_client_t;

static inline void desktop_close(desktop_client_t *c) {
    if(c->handle) close(c->handle-1);
    memset(c,0,sizeof(*c));
}

static inline int desktop_open(desktop_client_t *c,word op,word app,const char *name) {
    int fd=socket(AF_UNIX,SOCK_STREAM,0);
    if(fd<0) return -1;
    c->handle=fd+1;
    c->op=op;
    c->deadline=kernel_tic_ms(0)+1500;
    c->nonce=((word)c->deadline^(word)getpid())|1;
    word request[26+SPACE_NAME/4]={1,header(1,3),2,2,0};
    unsigned n=describe(request+5,EW_TEXT);
    request[4]=header(0,n+3);
    request[5+n]=3;
    request[6+n]=3;
    request[7+n]=header(DESK_CONTROL,5);
    request[8+n]=c->nonce;
    request[9+n]=op;
    request[10+n]=app;
    int bytes=(11+n)*4;
    if(name) {
        size_t length=strlen(name);
        if(op!=DESK_RENAME || length>=SPACE_NAME) { desktop_close(c); return -1; }
        request[7+n]=header(DESK_CONTROL,5+SPACE_NAME/4);
        memcpy(request+11+n,name,length);
        bytes+=SPACE_NAME;
    }
    if(fcntl(fd,F_SETFL,O_NONBLOCK)<0 ||
       connect(fd,(const struct sockaddr*)&endpoint,sizeof(endpoint)) ||
       send(fd,request,bytes,MSG_DONTWAIT)!=bytes) {
        desktop_close(c);
        return -1;
    }
    return 0;
}

/* Return 1 for a snapshot / accepted action, 2 for rejection, 0 if
 * incomplete, -1 for disconnect, timeout or protocol error. */
static inline int desktop_read(desktop_client_t *c,void *out,unsigned size) {
    if(c->deadline && kernel_tic_ms(0)>=c->deadline) return -1;
    word *data=c->data;
    int got=recv(c->handle-1,(char*)data+c->used,sizeof(c->data)-c->used,MSG_DONTWAIT);
    if(got<0 && errno==EAGAIN) return 0;
    if(got<=0) return -1;
    c->used+=got;
    int result=0;
    while(c->used>=8) {
        unsigned bytes=data[1]>>16;
        if(bytes<8 || bytes>sizeof(c->data) || bytes%4) return -1;
        if(bytes>c->used) break;
        if(data[0]==3) {
            if(bytes<12 || data[2]!=c->nonce) return -1;
            if(data[1]==header(DESK_CONTROL,5) && data[3]==c->op)
                return !out && data[4] ? 1:2;
            if(!out || data[1]!=header(DESK_STATE,3+size/4)) return -1;
            memcpy(out,data+3,size);
            result=1;
            c->deadline=0;
        }
        c->used-=bytes;
        memmove(data,(char*)data+bytes,c->used);
    }
    return result;
}

/* Nonblocking watch. A later call resubscribes after a broken stream. */
static inline int desktop_poll(desktop_client_t *c,desktop_state_t *out) {
    if(!c->handle && desktop_open(c,DESK_WATCH,0,NULL)) return -1;
    int rc=desktop_read(c,out,sizeof(*out));
    if(rc==0 || rc==1) return rc;
    desktop_close(c);
    return -1;
}

static inline int desktop_exchange(unsigned op,unsigned app,const char *name,void *out,unsigned size) {
    desktop_client_t c={0};
    if(desktop_open(&c,op,app,name)) return -1;
    int rc;
    while(!(rc=desktop_read(&c,out,size))) usleep(10000);
    desktop_close(&c);
    return rc==2 ? 0:rc;
}

static inline int desktop_call(unsigned op,unsigned app,desktop_state_t *out) {
    return desktop_exchange(op,app,NULL,out,sizeof(*out));
}

static inline int desktop_action(unsigned op,unsigned app) {
    return desktop_call(op,app,NULL);
}
