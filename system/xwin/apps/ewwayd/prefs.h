#pragma once
#ifndef EW_PREFS_HOST_TEST
#include <ewoksys/session.h>
#endif
#include <sys/stat.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Sixteen fixed application flags and one theme bit. No titles, paths,
 * commands or recent activity are restored from user-controlled data. */
enum { PREF_BITS=17, PREF_MASK=(1<<PREF_BITS)-1 };
static inline int prefs_home(session_info_t *user) {
    int uid=getuid();
    return uid>1 && !session_get_by_uid(uid,user) && user->uid==uid &&
        user->home[0]=='/' && memchr(user->home,0,sizeof(user->home));
}

static inline int prefs_path(char path[96],int version) {
    session_info_t user;
    if(!prefs_home(&user)) return -1;
    int n=snprintf(path,96,"%s/.ewwayd-shell-v%d",user.home,version);
    return n>0 && n<96 ? 0:-1;
}

/* Disable the optional Desktop panel for this user's next session.
 * Neither the boot profile nor the choice of NSH applications changes. */
static inline int prefs_native_shell(void) {
    session_info_t user;
    char path[96],data[3];
    struct stat st;
    if(!prefs_home(&user)) return 0;
    int n=snprintf(path,sizeof(path),"%s/.ewwayd-native-shell",user.home);
    if(n<=0 || n>=(int)sizeof(path) || stat(path,&st) || !S_ISREG(st.st_mode) ||
       st.st_uid!=getuid() || st.st_size!=2) return 0;
    int fd=open(path,O_RDONLY|O_NONBLOCK);
    if(fd<0) return 0;
    int enabled=read(fd,data,sizeof(data))==2 && !memcmp(data,"1\n",2);
    close(fd);
    return enabled;
}

static inline int prefs_read(const char *path,int version) {
    struct stat st;
    char data[6+PREF_BITS];
    int bits=version==1 ? 8:PREF_BITS;
    if(stat(path,&st) || !S_ISREG(st.st_mode) || st.st_uid!=getuid()) return -1;
    int fd=open(path,O_RDONLY|O_NONBLOCK);
    if(fd<0) return -1;
    int n=read(fd,data,sizeof(data));
    close(fd);
    if(n!=bits+5 || memcmp(data,version==1 ? "EW1:":"EW2:",4) || data[bits+4]!='\n') return -1;
    int value=0;
    for(int i=0;i<bits;i++) {
        if(data[4+i]!='0' && data[4+i]!='1') return -1;
        value|=(data[4+i]-'0')<<i;
    }
    /* P8 pins occupy bits 0..6, with the theme in bit 7. Leave v1
     * untouched so rolling back never exposes P9-only settings to P8. */
    return version==1 ? (value&127)|((value&128)<<9):value;
}

static inline int prefs_load(void) {
    char path[96];
    if(prefs_path(path,2)) return -1;
    struct stat st;
    if(!stat(path,&st)) return prefs_read(path,2);
    return prefs_path(path,1) ? -1:prefs_read(path,1);
}

/* Worker only. EwokOS rename copies then unlinks. Use one fixed-size
 * overwrite instead. Incomplete records fail the strict read check. */
static inline int prefs_save(unsigned value) {
    char path[96],data[]="EW2:00000000000000000\n";
    if(value>PREF_MASK || prefs_path(path,2)) return -1;
    for(int i=0;i<PREF_BITS;i++) data[4+i]+=(value>>i)&1;
    struct stat st;
    int create=stat(path,&st)!=0;
    if(!create && prefs_read(path,2)<0) return -1;
    int fd=open(path,O_WRONLY|O_NONBLOCK|(create ? O_CREAT|O_EXCL:0),0600);
    if(fd<0) return -1;
    int n=write(fd,data,sizeof(data)-1);
    close(fd);
    return n==sizeof(data)-1 && prefs_read(path,2)==(int)value ? 0:-1;
}

#include "services.h"
#include <stddef.h>
/* WS2 appends per-output ratios to the WS1 prefix. No app content,
 * client identity, or restore commands are persisted. */
enum { WS1_BYTES=offsetof(space_record_t,nested) };

static inline int space_name_valid(const char name[SPACE_NAME]) {
    const unsigned char *p=(const unsigned char *)name,*end=p+SPACE_NAME;
    while(p<end && *p) {
        unsigned c=*p++;
        if(c<32 || c==127) return 0;
        if(c<128) continue;
        if(c<0xc2 || c>0xf4) return 0;
        unsigned n=c<0xe0 ? 1:c<0xf0 ? 2:3;
        if((unsigned)(end-p)<=n || (c==0xc2 && *p<0xa0) || (c==0xe0 && *p<0xa0) ||
           (c==0xed && *p>=0xa0) || (c==0xf0 && *p<0x90) || (c==0xf4 && *p>=0x90)) return 0;
        while(n--) if((*p++&0xc0)!=0x80) return 0;
    }
    if(p==end) return 0;
    while(p<end) if(*p++) return 0;
    return 1;
}

static inline int space_valid(const space_prefs_t *s) {
    if(!s->count || s->count>SPACE_COUNT) return 0;
    for(int i=0;i<SPACE_COUNT;i++)
        if(s->mode[i]>3 || (s->ratio[i] && (s->ratio[i]<100 || s->ratio[i]>900)) ||
           !space_name_valid(s->names[i])) return 0;
    for(int i=0;i<DESK_APPS;i++) if(s->home[i]>s->count) return 0;
    return !s->home[EW_APP_desktop-1];
}

static inline int space_path(char path[96]) {
    session_info_t user;
    if(!prefs_home(&user)) return -1;
    int n=snprintf(path,96,"%s/.ewwayd-spaces-v1",user.home);
    return n>0 && n<96 ? 0:-1;
}

/* Return the shortest compatible format or reject the entire snapshot.
 * Cut zero is reserved. Retired spaces cannot retain hidden preferences. */
static inline int space_bytes(const space_record_t *r) {
    if(!space_valid(&r->prefs)) return -1;
    int bytes=WS1_BYTES;
    for(unsigned i=0;i<SPACE_COUNT;i++)
        for(int h=0;h<SPACE_OUTPUTS;h++)
            for(int j=0;j<SPACE_CUTS;j++) {
                unsigned v=r->nested[i][h][j];
                if(!v) continue;
                if(i>=r->prefs.count || !j || v<100 || v>900) return -1;
                bytes=sizeof(*r);
            }
    return bytes;
}

static inline int space_load(space_record_t *r) {
    struct stat st;
    char path[96];
    if(space_path(path) || lstat(path,&st) || !S_ISREG(st.st_mode) ||
       st.st_uid!=getuid() || (st.st_size!=WS1_BYTES && st.st_size!=sizeof(*r))) return -1;
    int fd=open(path,O_RDONLY|O_NONBLOCK);
    if(fd<0) return -1;
    memset(r,0,sizeof(*r));
    int n=read(fd,r,st.st_size);
    close(fd);
    if(n!=st.st_size || memcmp(r->version,n==WS1_BYTES ? "WS1:":"WS2:",4) ||
       space_bytes(r)!=n) return -1;
    return 0;
}

/* Worker only. Keep both the write buffer and readback off the thread stack. */
static inline int space_save(space_record_t *r) {
    struct stat st;
    char path[96];
    int bytes=space_bytes(r);
    if(space_path(path) || bytes<0) return -1;
    int create=lstat(path,&st)!=0;
    if(!create && (!S_ISREG(st.st_mode) || st.st_uid!=getuid())) return -1;
    int fd=open(path,O_WRONLY|O_NONBLOCK|(create ? O_CREAT|O_EXCL:
                st.st_size==bytes ? 0:O_TRUNC),0600);
    if(fd<0) return -1;
    memcpy(r->version,bytes==WS1_BYTES ? "WS1:":"WS2:",4);
    int n=write(fd,r,bytes);
    close(fd);
    static space_record_t check;
    return n==bytes && !space_load(&check) && !memcmp(&check,r,sizeof(check)) ? 0:-1;
}
