/* Client-only OS hooks. EwokOS has no epoll and does not set CLOEXEC
 * atomically. This adapter is for the single-threaded probe only. */
#include "wayland-os.h"
#include <fcntl.h>
#include <unistd.h>
#include <string.h>

static int cloexec(int fd) {
    if(fd>=0 && fcntl(fd,F_SETFD,FD_CLOEXEC)<0) {
        close(fd);
        return -1;
    }
    return fd;
}

int wl_os_socket_cloexec(int domain,int type,int protocol) {
    return cloexec(socket(domain,type,protocol));
}

int wl_os_dupfd_cloexec(int fd,int minfd) {
    return cloexec(minfd ? fcntl(fd,F_DUPFD,minfd) : dup(fd));
}

ssize_t wl_os_recvmsg_cloexec(int fd,struct msghdr *msg,int flags) {
    ssize_t n=recvmsg(fd,msg,flags);
    if(n<=0) return n;
    /* The guest socket implementation supports one SCM_RIGHTS fd. */
    struct cmsghdr *c=CMSG_FIRSTHDR(msg);
    if(c && c->cmsg_level==SOL_SOCKET && c->cmsg_type==SCM_RIGHTS &&
            c->cmsg_len==CMSG_LEN(sizeof(int))) {
        int right;
        memcpy(&right,CMSG_DATA(c),sizeof(right));
        if(cloexec(right)<0) return -1;
    }
    return n;
}
