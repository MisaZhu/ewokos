/* Disposable guest supervisor and raw wire client. No toolkit translation. */
#include "wire.h"
#include <ewoksys/proc.h>
#include <stdlib.h>

enum { DISPLAY=1, REG, COMP, WM_ID, SHM_ID, SEAT_ID, CLIP, EDIT, KBD, POOL, BUF,
       SYNC, SURF=20, XDG=30, TOP=40, FRAME=50 };
#define CHECK(e) do { if(!(e)) { klog("P7_TEXT_FAIL line=%d errno=%d\n",__LINE__,errno); exit(1); } } while(0)
static int fd,entered,synced,key_down,key_up,frame,commits,pastes,actions;
static word serial[2],token=11;
static char preedit[64];
static const char *const expected[]={"A","é","中","🙂","x"};

static void request(word id,word op,const word *args,unsigned n,int mem) {
    word m[32]={id,header(op,n+2)};
    CHECK(n<=30);
    if(n) memcpy(m+2,args,n*4);
    struct iovec vec={m,(n+2)*4};
    struct msghdr msg={.msg_iov=&vec,.msg_iovlen=1};
    control_t ctrl={0};
    if(mem>=0) {
        msg.msg_control=ctrl.bytes;
        msg.msg_controllen=sizeof(ctrl.bytes);
        struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
        c->cmsg_level=SOL_SOCKET;
        c->cmsg_type=SCM_RIGHTS;
        c->cmsg_len=CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c),&mem,sizeof(mem));
    }
    CHECK(sendmsg(fd,&msg,0)==(int)vec.iov_len);
}
#define SEND(id,op,...) request(id,op,(word[]){__VA_ARGS__},sizeof((word[]){__VA_ARGS__})/4,-1)

static void bind_name(word name,word id) {
    word a[20]={0};
    unsigned n=describe(a,name);
    a[n]=id;
    request(REG,0,a,n+1,-1);
}

static void event(void) {
    word m[520];
    unsigned used=0,bytes=8;
    while(used<bytes) {
        control_t ctrl={0};
        struct iovec vec={(char*)m+used,bytes-used};
        struct msghdr msg={.msg_iov=&vec,.msg_iovlen=1,.msg_control=ctrl.bytes,
                           .msg_controllen=sizeof(ctrl.bytes)};
        int got=recvmsg(fd,&msg,0);
        CHECK(got>0 && !(msg.msg_flags&MSG_CTRUNC));
        struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
        if(c) {
            int mem;
            CHECK(c->cmsg_len==CMSG_LEN(sizeof(mem)));
            memcpy(&mem,CMSG_DATA(c),sizeof(mem));
            close(mem); /* wl_keyboard.keymap */
        }
        used+=got;
        if(used==8) {
            bytes=m[1]>>16;
            CHECK(bytes>=8 && !(bytes%4) && bytes<=sizeof(m));
        }
    }
    word id=m[0],op=m[1]&65535;
    if(id==WM_ID) SEND(WM_ID,3,m[2]);
    if(id==SYNC && !op) synced=1;
    if(id==XDG || id==XDG+1) {
        serial[id-XDG]=m[2];
        SEND(id,4,m[2]);
    }
    if(id==FRAME || id==FRAME+1) frame=id;
    if(id==KBD) {
        if(op==1) entered=m[3];
        if(op==2) entered=0;
        if(op==3 && m[4]==30) {
            if(m[5]) key_down++;
            else key_up++;
        }
    }
    if(id!=EDIT) return;
    CHECK(bytes>=20 && m[2]==SURF && m[3]==token);
    if(op==3) {
        CHECK(bytes==20 && m[4]==(actions ? 28u:14u));
        actions++;
        return;
    }
    CHECK(m[4] && m[4]<=2048 && bytes==20+4*padded_words(m[4]));
    const char *s=(const char*)(m+5);
    CHECK(!s[m[4]-1] && strlen(s)==m[4]-1);
    if(op==0) {
        CHECK(commits<5 && !strcmp(s,expected[commits]));
        commits++;
    } else if(op==1) {
        CHECK(m[4]<=sizeof(preedit));
        memcpy(preedit,s,m[4]);
    } else {
        CHECK(op==2 && token==12 && !strcmp(s,"abc"));
        pastes++;
    }
}

static void sync_server(void) {
    synced=0;
    SEND(DISPLAY,0,SYNC);
    while(!synced) event();
}

static void map_window(int i) {
    SEND(COMP,0,SURF+i);
    SEND(WM_ID,2,XDG+i,SURF+i);
    SEND(XDG+i,1,TOP+i);
    SEND(SURF+i,6);
    while(!serial[i]) event();
    SEND(SURF+i,1,BUF,0,0);
    SEND(SURF+i,3,FRAME+i);
    SEND(SURF+i,6);
    while(frame!=FRAME+i || entered!=SURF+i) event();
}

int main(void) {
    int pid=fork();
    CHECK(pid>=0);
    if(!pid) return proc_exec("/apps/ewwayd/server native");
    fd=socket(AF_UNIX,SOCK_STREAM,0);
    CHECK(fd>=0);
    int tries=0;
    while(connect(fd,(const struct sockaddr*)&endpoint,sizeof(endpoint))) {
        CHECK(++tries<200);
        usleep(50000);
    }
    SEND(DISPLAY,1,REG);
    bind_name(COMPOSITOR,COMP);
    bind_name(WM,WM_ID);
    bind_name(SHM,SHM_ID);
    bind_name(SEAT,SEAT_ID);
    bind_name(EW_TEXT,CLIP);
    bind_name(EW_INPUT,EDIT);
    SEND(SEAT_ID,1,KBD);
    int mem=memfd_create("input",0);
    CHECK(mem>=0 && !ftruncate(mem,128*128*4));
    request(SHM_ID,0,(word[]){POOL,128*128*4},2,mem);
    close(mem);
    SEND(POOL,0,BUF,0,128,128,512,1);
    SEND(POOL,1);
    map_window(0);
    SEND(EDIT,0,SURF,token);
    sync_server();
    klog("P7_TEXT_READY\n");
    while(commits<4 || actions<2) event();
    CHECK(key_down==1 && key_up==1);
    klog("P7_TEXT_UTF8_OK\n");
    while(strcmp(preedit,"ni")) event();
    /* Change fields without changing keyboard focus. Only the request
     * carrying the new token can produce a paste. */
    SEND(CLIP,0,4,0x00636261);
    SEND(EDIT,0,SURF,12);
    sync_server();
    CHECK(!*preedit);
    token=12;
    SEND(EDIT,1,SURF,11);
    SEND(EDIT,1,SURF,12);
    sync_server();
    CHECK(pastes==1);
    klog("P7_TEXT_FIELD_OK\n");
    while(strcmp(preedit,"hao")) event();
    map_window(1);
    CHECK(!*preedit);
    SEND(EDIT,1,SURF,12);
    SEND(EDIT,0,SURF,12);
    SEND(TOP+1,0);
    SEND(XDG+1,0);
    SEND(SURF+1,0);
    while(entered!=SURF) event();
    SEND(EDIT,1,SURF,12);
    sync_server();
    CHECK(pastes==1);
    token=13;
    SEND(EDIT,0,SURF,token);
    sync_server();
    klog("P7_TEXT_REFOCUSED\n");
    while(commits<5) event();
    SEND(TOP,0);
    SEND(XDG,0);
    SEND(SURF,0);
    sync_server();
    CHECK(!entered && pastes==1 && commits==5 && actions==2);
    close(fd);
    klog("P7_TEXT_PASS\n");
    for(;;) usleep(1000000);
}
