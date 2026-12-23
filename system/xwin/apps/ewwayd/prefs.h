#pragma once
#include <ewoksys/session.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Seven fixed application flags and one theme bit. No titles, paths,
 * commands or recent activity are restored from user-controlled data. */
static inline int prefs_path(char path[96]) {
    session_info_t user;
    int uid=getuid();
    if(uid<=1 || session_get_by_uid(uid,&user) || user.uid!=uid || user.home[0]!='/'
       || !memchr(user.home,0,sizeof(user.home))) return -1;
    snprintf(path,96,"%s/.ewwayd-shell-v1",user.home);
    return 0;
}

static inline int prefs_read(const char *path) {
    struct stat st;
    char data[14];
    if(stat(path,&st) || !S_ISREG(st.st_mode) || st.st_uid!=getuid()) return -1;
    int fd=open(path,O_RDONLY|O_NONBLOCK);
    if(fd<0) return -1;
    int n=read(fd,data,sizeof(data));
    close(fd);
    if(n!=13 || memcmp(data,"EW1:",4) || data[12]!='\n') return -1;
    int value=0;
    for(int i=0;i<8;i++) {
        if(data[4+i]!='0' && data[4+i]!='1') return -1;
        value|=(data[4+i]-'0')<<i;
    }
    return value;
}

static inline int prefs_load(void) {
    char path[96];
    return prefs_path(path) ? -1:prefs_read(path);
}

/* Worker only. EwokOS rename copies then unlinks. Use one fixed-size
 * overwrite instead. Incomplete records fail the strict read check. */
static inline int prefs_save(unsigned value) {
    char path[96],data[]="EW1:00000000\n";
    if(value>255 || prefs_path(path)) return -1;
    for(int i=0;i<8;i++) data[4+i]+=(value>>i)&1;
    struct stat st;
    int create=stat(path,&st)!=0;
    if(!create && prefs_read(path)<0) return -1;
    int fd=open(path,O_WRONLY|O_NONBLOCK|(create ? O_CREAT|O_EXCL:0),0600);
    if(fd<0) return -1;
    int n=write(fd,data,sizeof(data)-1);
    close(fd);
    return n==sizeof(data)-1 && prefs_read(path)==(int)value ? 0:-1;
}
