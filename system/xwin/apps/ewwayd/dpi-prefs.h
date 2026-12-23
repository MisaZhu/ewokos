#pragma once
#include "dpi.h"
#include "prefs.h"
enum { DPI_DEFAULT=3111 };
static inline int dpi_selector(void) {
    char buf[3];
    int fd=open("/etc/wayland-p12",O_RDONLY|O_NONBLOCK);
    if(fd<0) return 0;
    int selected=read(fd,buf,sizeof(buf))==2 && !memcmp(buf,"1\n",2);
    close(fd);
    return selected;
}
static inline int dpi_path(char path[96]) {
    session_info_t user;
    int uid=getuid();
    if(uid<=1 || session_get_by_uid(uid,&user) || user.uid!=uid ||
       user.home[0]!='/' || !memchr(user.home,0,sizeof(user.home))) return -1;
    int n=snprintf(path,96,"%s/.ewwayd-dpi-v1",user.home);
    return n>0 && n<96 ? 0:-1;
}
static inline int dpi_load(void) {
    struct stat st;
    char path[96],buf[10];
    if(dpi_path(path) || lstat(path,&st) || !S_ISREG(st.st_mode) || st.st_uid!=getuid())
        return DPI_DEFAULT;
    int fd=open(path,O_RDONLY|O_NONBLOCK);
    if(fd<0) return DPI_DEFAULT;
    int n=read(fd,buf,sizeof(buf)),code=0;
    close(fd);
    if(n!=9 || memcmp(buf,"DP1:",4) || buf[8]!='\n') return DPI_DEFAULT;
    for(int i=4;i<8;i++) {
        if(buf[i]<'0'||buf[i]>'9') return DPI_DEFAULT;
        code=10*code+buf[i]-'0';
    }
    return dpi_valid(code) ? code:DPI_DEFAULT;
}
static inline int dpi_save(int code) {
    struct stat st;
    char path[96],buf[10];
    if(!dpi_valid(code) || dpi_path(path)) return 0;
    int create=lstat(path,&st)!=0;
    if(!create && (!S_ISREG(st.st_mode) || st.st_uid!=getuid())) return 0;
    int fd=open(path,O_WRONLY|O_NONBLOCK|(create ? O_CREAT|O_EXCL:O_TRUNC),0600);
    if(fd<0) return 0;
    snprintf(buf,sizeof(buf),"DP1:%d\n",code);
    int n=write(fd,buf,9);
    close(fd);
    return n==9 && dpi_load()==code;
}
