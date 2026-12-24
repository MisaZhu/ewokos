#include <ewoksys/ipc_router.h>
#include <stdint.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <ewoksys/posix_ipc.h>
#include <stddef.h>
#include "sys/socket.h"
#include "netinet/in.h"
#include <netdb.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <ewoksys/vdevice.h>
#include <errno.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ewoksys/vfs.h>
#include <sys/time.h>
#include <time.h>
#include <netinet/tcp.h>

const struct in6_addr in6addr_any = IN6ADDR_ANY_INIT;

static uint32_t fcntl_wait_event(int cmd) {
    switch (cmd) {
        case SOCK_OPEN:
        case SOCK_BIND:
        case SOCK_LISTEN:
        case SOCK_LINK:
        case SOCK_SETOPT:
        case SOCK_GETOPT:
        case SOCK_GETNAME:
        case SOCK_GETPEER:
            /*
             * netd completes these control-path commands on the per-socket
             * worker now. They do not have a semantic readiness edge of their
             * own, so use WR as the generic completion channel: the worker
             * posts VFS_EVT_WR on finish and do_vfs_fcntl() waits on per-fd
             * visibility, so a shared /dev/net0 node does not smear readiness
             * across sibling sockets.
             */
            return VFS_EVT_WR;
        case SOCK_RECV:
        case SOCK_RECVFROM:
        case SOCK_RECVFROM_BATCH:
        case SOCK_ACCEPT:
            return VFS_EVT_RD;
        case SOCK_CONNECT:
        case SOCK_SEND:
        case SOCK_SENDTO:
            return VFS_EVT_WR;
        default:
            return 0;
    }
}

static int fcntl_wait_uses_fd_visibility(int cmd) {
    switch (cmd) {
        case SOCK_RECV:
        case SOCK_RECVFROM:
        case SOCK_RECVFROM_BATCH:
        case SOCK_ACCEPT:
        case SOCK_CONNECT:
        case SOCK_SEND:
        case SOCK_SENDTO:
            return 1;
        default:
            return 0;
    }
}


static bool sock_is_nonblocking(int fd) {
    int flags = vfs_get_flags(fd);
    return flags >= 0 && (flags & O_NONBLOCK) != 0;
}

/*
 * netd reports its internal "invalid socket" status as -17 and most
 * control-path failures as a bare -1 without an errno.  POSIX callers only
 * understand -1 plus errno, so normalize both here: never leak netd's
 * negative status codes, and never leave errno at zero on a failure.
 */
static int sock_fail(int ret, int fallback_errno) {
    if(errno == 0)
        errno = (ret == -17) ? EBADF : fallback_errno;
    return -1;
}

static int do_vfs_fcntl(int fd, int cmd, proto_t* arg_in, proto_t* arg_out){
    int ret;
    fsinfo_t info;
    if(vfs_get_by_fd(fd, &info) != 0) {
        errno = EBADF;
        return -1;
    }
    uint32_t wait_event = fcntl_wait_event(cmd);
    bool readiness_cmd = fcntl_wait_uses_fd_visibility(cmd) != 0;
    while(1){
        errno = 0;
        ret = vfs_fcntl(fd, cmd,  arg_in , arg_out);
        if(ret != VFS_ERR_RETRY)
            break;
        /*
         * Data-path operations honour O_NONBLOCK.  Control-path operations
         * (OPEN/BIND/LISTEN/LINK/SETOPT/GETOPT) are completion-based, not
         * readiness-based, and must still wait for netd's worker even when
         * the fd is non-blocking.
         */
        if(readiness_cmd && sock_is_nonblocking(fd)) {
            errno = (cmd == SOCK_CONNECT) ? EINPROGRESS : EAGAIN;
            return -1;
        }
        if(wait_event == 0 || info.node == 0) {
            usleep(3000);
            continue;
        }
        /*
         * Only readiness-driven commands should wait via fd-local visibility.
         * Control-path fcntls such as OPEN/BIND/LISTEN/LINK complete via a
         * synthetic sticky WR edge from netd's worker and do NOT have a
         * corresponding live writable state; forcing them through
         * vfs_get_poll_events(fd) would hide their only completion signal.
         */
        if(readiness_cmd) {
            if(vfs_block_by_fd(fd, wait_event) != 0) {
                if(errno == 0)
                    errno = EINTR;
                return -1;
            }
        } else if(vfs_block(info.node, wait_event) != 0) {
            if(errno == 0)
                errno = EINTR;
            return -1;
        }
    };

    if(ret != 0 && errno == 0)
        errno = EIO;
    return ret;
}

int socket (int domain, int type, int protocol){
    if(domain == AF_UNIX) {
        if(protocol || type != SOCK_STREAM) return px_fail(EPROTONOSUPPORT);
        px_req_t q = {0};
        return px_call(PX_SOCKET, &q, NULL) ? -1 : px_adopt(q.handle);
    }

    int ret;
    proto_t in,out;
    int flags = type & (SOCK_NONBLOCK | SOCK_CLOEXEC);
    int base_type = type & SOCK_TYPE_MASK;

    if(domain != AF_INET) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    if(base_type != SOCK_STREAM && base_type != SOCK_DGRAM &&
            base_type != SOCK_RAW) {
        errno = EINVAL;
        return -1;
    }
    if((base_type == SOCK_STREAM && protocol != 0 && protocol != IPPROTO_TCP) ||
            (base_type == SOCK_DGRAM && protocol != 0 && protocol != IPPROTO_UDP)) {
        errno = EPROTONOSUPPORT;
        return -1;
    }

    int fd = open("/dev/net0", 0);
    if(fd < 0)
        return -1;
    PF->init(&in)->addi(&in, domain)->addi(&in, base_type)->addi(&in, protocol);
    PF->init(&out);
    ret = do_vfs_fcntl(fd, SOCK_OPEN, &in , &out);
    if(ret != 0) {
        int saved_errno = errno;
        PF->clear(&in);
        PF->clear(&out);
        close(fd);
        errno = saved_errno != 0 ? saved_errno : EIO;
        return -1;
    }
    int sock = proto_read_int(&out);
    PF->clear(&in);
    PF->clear(&out);

    if (sock < 0) {
        int saved_errno = (sock == -17) ? EAFNOSUPPORT : ENFILE;
        close(fd);
        errno = saved_errno;
        return -1;
    }

    fsinfo_t info;
    if(vfs_get_by_fd(fd, &info) != 0) {
        close(fd);
        errno = EBADF;
        return -1;
    }

    /*
     * Apply the socket(2) flags.  netd only knows the base type, so
     * these cannot be passed through to it; doing them here keeps the
     * SOCK_NONBLOCK/SOCK_CLOEXEC contract of ported POSIX code (libuv uses
     * both on every socket it creates).
     */
    if(flags & SOCK_NONBLOCK) {
        int fl = fcntl(fd, F_GETFL);
        if(fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) {
            int saved_errno = errno != 0 ? errno : EIO;
            close(fd);
            errno = saved_errno;
            return -1;
        }
    }
    if(flags & SOCK_CLOEXEC) {
        if(fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
            int saved_errno = errno != 0 ? errno : EIO;
            close(fd);
            errno = saved_errno;
            return -1;
        }
    }
    return fd;
}

int socketpair (int domain, int type, int protocol,int fds[2]){
    if(!fds) return px_fail(EINVAL);
    if(domain != AF_UNIX) return px_fail(EAFNOSUPPORT);
    if(protocol || (type != SOCK_STREAM && type != SOCK_DGRAM))
        return px_fail(EPROTONOSUPPORT);
    px_req_t q = {.flags=type == SOCK_DGRAM ? PX_DGRAM : 0};
    if(px_call(PX_PAIR, &q, NULL)) return -1;
    int a = px_adopt(q.handle);
    if(a < 0) {
        q.handle = q.other;
        px_call(PX_CLOSE, &q, NULL);
        return -1;
    }
    int b = px_adopt(q.other);
    if(b < 0) {
        close(a);
        return -1;
    }
    fds[0] = a;
    fds[1] = b;
    return 0;
}

extern mode_t ewok_umask_get(void);

static int local_address(int fd, unsigned op, const struct sockaddr* addr, uint32_t len) {
    const struct sockaddr_un* un = (const struct sockaddr_un*)addr;
    size_t base = offsetof(struct sockaddr_un, sun_path);
    if(!addr || len <= base || len > sizeof(*un) || un->sun_family != AF_UNIX)
        return px_fail(EINVAL);
    size_t n = strnlen(un->sun_path, len-base);
    if(!n) return px_fail(EINVAL);
    if(n >= PX_NAME) return px_fail(ENAMETOOLONG);
    px_req_t q = {.handle=px_local(fd), .mode=0777 & ~ewok_umask_get()};
    memcpy(q.name, un->sun_path, n);
    return px_call(op, &q, NULL);
}

static int local_name(int fd, unsigned op, struct sockaddr* addr, uint32_t* len) {
    if(!addr || !len) return px_fail(EFAULT);
    px_req_t q = {.handle=px_local(fd)};
    if(px_call(op, &q, NULL)) return -1;
    struct sockaddr_un un = {.sun_family=AF_UNIX};
    strcpy(un.sun_path, q.name);
    size_t n = offsetof(struct sockaddr_un, sun_path);
    if(q.name[0]) n += strlen(q.name)+1;
    memcpy(addr, &un, *len < n ? *len : n);
    *len = n;
    return 0;
}

static int local_io(int fd, void* buf, uint32_t n, int flags, int writing, unsigned* actual) {
    if(flags & ~(MSG_DONTWAIT | (writing ? MSG_NOSIGNAL : MSG_PEEK)))
        return px_fail(ENOTSUP);
    unsigned opts = (flags & MSG_DONTWAIT ? PX_NONBLOCK : 0) | (flags & MSG_PEEK ? PX_PEEK : 0);
    return px_io(fd, buf, n, writing, opts, actual);
}

int bind (int fd, const struct sockaddr* addr, uint32_t len){
    if(px_local(fd)) return local_address(fd, PX_BIND, addr, len);

    int ret;
    proto_t in,out;
    
    PF->init(&in)->add(&in, addr, len);
    PF->init(&out);
    ret = do_vfs_fcntl(fd, SOCK_BIND, &in , &out);
    if(ret == 0) {
        ret = proto_read_int(&out);
        if(ret < 0) {
            int code = proto_read_int(&out);
            errno = code ? code : EADDRINUSE;
            ret = -1;
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return ret;
}

static int sock_get_name(int fd, struct sockaddr* addr, uint32_t* len, int cmd) {
    proto_t in, out;
    if(!addr || !len) { errno = EINVAL; return -1; }
    PF->init(&in);
    PF->init(&out);
    int ret = do_vfs_fcntl(fd, cmd, &in, &out);
    if(ret == 0) {
        ret = proto_read_int(&out);
        if(ret < 0) {
            int code = proto_read_int(&out);
            errno = code ? code : EIO;
            ret = -1;
        } else {
            uint32_t actual = proto_read_int(&out);
            proto_read_to(&out, addr, *len < actual ? *len : actual);
            *len = actual;
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return ret;
}

int getsockname (int fd, struct sockaddr* addr,uint32_t * len){
    if(px_local(fd)) return local_name(fd, PX_NAME_LOCAL, addr, len);

    return sock_get_name(fd, addr, len, SOCK_GETNAME);
}

int connect (int fd, const struct sockaddr* addr, uint32_t len){
    if(px_local(fd)) return local_address(fd, PX_CONNECT, addr, len);

    int ret;
    proto_t in,out;
    fsinfo_t info;
    if(vfs_get_by_fd(fd, &info) != 0)
        { errno = EBADF; return -1; }

    PF->init(&in)->add(&in, addr, len);
    PF->init(&out);
    ret = do_vfs_fcntl(fd, SOCK_CONNECT, &in , &out);
    if(ret == 0) {
        int sock_errno;
        ret = proto_read_int(&out);
        sock_errno = proto_read_int(&out);
        if (ret < 0) {
            if(sock_errno != 0) errno = sock_errno;
            ret = sock_fail(ret, ECONNREFUSED);
        }
    }
    PF->clear(&in);
    PF->clear(&out);

    return ret;
}

int getpeername (int fd, struct sockaddr* addr,uint32_t * len){
    if(px_local(fd)) return local_name(fd, PX_NAME_PEER, addr, len);

    return sock_get_name(fd, addr, len, SOCK_GETPEER);
}

/* Only connected send/recv can use netd's read/write callbacks.
 * Keep address-bearing datagrams and unsupported flags on the old ABI. */
static int network_io(int fd, fsinfo_t* info, void* data, uint32_t n, int flags,
                      int writing, int* result) {
    if(!n || !data || (flags & ~(MSG_DONTWAIT | MSG_NOSIGNAL))) return 0;
    for(;;) {
        ipc_io_request_t req = {.operation=writing ? IPC_IO_WRITE : IPC_IO_READ,
            .required=IPC_IO_SOCKET, .size=n, .fd=fd};
        if(!ipc_router_io(info->mount_pid, fd, info, 0, data, &req, result))
            return 0;
        if(*result != VFS_ERR_RETRY) return 1;
        *result = -1;
        if((flags & MSG_DONTWAIT) || (vfs_get_flags(fd) & O_NONBLOCK)) {
            errno = EAGAIN;
            return 1;
        }
        if(vfs_block_by_fd(fd, writing ? VFS_EVT_WR : VFS_EVT_RD)) return 1;
    }
}

int32_t send (int fd, const void *buf, uint32_t n, int flags){
    if(px_local(fd)) return local_io(fd, (void*)buf, n, flags, 1, NULL);

    int ret;
    proto_t in,out;
    fsinfo_t info;
    if(vfs_get_by_fd(fd, &info) != 0)
        { errno = EBADF; return -1; }

    if(network_io(fd, &info, (void*)buf, n, flags, 1, &ret)) return ret;
    PF->init(&in)->add(&in, buf, n);
    PF->init(&out);
    ret = do_vfs_fcntl(fd, SOCK_SEND, &in , &out);
    if(ret == 0) {
        int sock_errno;
        ret = proto_read_int(&out);
        sock_errno = proto_read_int(&out);
        if (ret < 0) {
            if(sock_errno != 0) errno = sock_errno;
            ret = sock_fail(ret, EIO);
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return ret;
}

int32_t recv (int fd, void *buf, uint32_t n, int flags){
    if(px_local(fd)) return local_io(fd, buf, n, flags, 0, NULL);

    int ret;
    proto_t in,out;
    fsinfo_t info;
    if(vfs_get_by_fd(fd, &info) != 0)
        { errno = EBADF; return -1; }

    if(network_io(fd, &info, (void*)buf, n, flags, 0, &ret)) return ret;
    PF->init(&in)->addi(&in, n);
    PF->init(&out);
    ret = do_vfs_fcntl(fd, SOCK_RECV, &in , &out);
    if(ret == 0) {
        int sock_errno;
        ret = proto_read_int(&out);
        if(ret > 0){
           proto_read_to(&out, buf, ret);
        }
        sock_errno = proto_read_int(&out);
        if (ret < 0) {
            if(sock_errno != 0) errno = sock_errno;
            ret = sock_fail(ret, EIO);
        }
    }
    PF->clear(&in);
    PF->clear(&out);

    return ret;
}

int32_t sendto (int fd, const void *buf, uint32_t n,
               int flags, const struct sockaddr* addr,
               uint32_t addr_len){
    if(px_local(fd)) return addr ? px_fail(EISCONN) : send(fd, buf, n, flags);

    int ret;
    proto_t in,out;
    fsinfo_t info;
    if(vfs_get_by_fd(fd, &info) != 0)
        { errno = EBADF; return -1; }
    
    PF->init(&in)->add(&in, buf, n)->add(&in, addr, addr_len);
    PF->init(&out);
    ret = do_vfs_fcntl(fd, SOCK_SENDTO, &in , &out);
    if(ret == 0) {
        int sock_errno;
        ret = proto_read_int(&out);
        sock_errno = proto_read_int(&out);
        if (ret < 0) {
            if(sock_errno != 0) errno = sock_errno;
            ret = sock_fail(ret, EIO);
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return ret;
}

int32_t recvfrom (int fd, void * buf, uint32_t n,
             int flags, struct sockaddr* addr,
             uint32_t * addr_len){
    if(px_local(fd)) {
        if(addr && getpeername(fd, addr, addr_len)) return -1;
        return recv(fd, buf, n, flags);
    }

    int ret;
    uint32_t out_addr_len;
    proto_t in,out;
    fsinfo_t info;
    if(vfs_get_by_fd(fd, &info) != 0)
        { errno = EBADF; return -1; }

    PF->init(&in)->addi(&in, n)->addi(&in, addr_len ? *addr_len : 0);
    PF->init(&out);
    ret = do_vfs_fcntl(fd, SOCK_RECVFROM, &in , &out);
    if(ret == 0) {
        int sock_errno;
        ret = proto_read_int(&out);
        if(ret > 0){
            out_addr_len = (uint32_t)proto_read_int(&out);
            proto_read_to(&out, buf, ret);
            if (addr != NULL && addr_len != NULL) {
                uint32_t copy_len = *addr_len < out_addr_len ? *addr_len : out_addr_len;
                proto_read_to(&out, addr, copy_len);
                *addr_len = out_addr_len;
            }
        }
        sock_errno = proto_read_int(&out);
        if (ret < 0) {
            if(sock_errno != 0) errno = sock_errno;
            ret = sock_fail(ret, EIO);
        }
    }
    PF->clear(&in);
    PF->clear(&out);

    return ret;
}

/*
 * Pull up to `max` datagrams with a single IPC. Returns the number of
 * datagrams written into `buf` (each record is [u32 len][payload]), or -1.
 * The per-datagram IPC of recvfrom() costs more than the rest of the receive
 * path put together at line rate.
 */
int32_t recvfrom_batch(int fd, void *buf, uint32_t size, int max,
        uint32_t *lens, struct sockaddr *addrs, uint32_t *addr_lens) {
    proto_t in, out;
    int ret;

    if (buf == NULL || size == 0 || max <= 0)
        return -1;
    PF->init(&in)->addi(&in, (int32_t)size)->addi(&in, max);
    PF->init(&out);
    ret = do_vfs_fcntl(fd, SOCK_RECVFROM_BATCH, &in, &out);
    if (ret != 0) {
        PF->clear(&in);
        PF->clear(&out);
        return ret == VFS_ERR_RETRY ? -2 : -1;
    }

    uint8_t *out_buf = (uint8_t *)buf;
    uint32_t pos = 0;
    int count = 0;
    for (;;) {
        int32_t len = proto_read_int(&out);
        if (len < 0)
            break;
        uint32_t alen = (uint32_t)proto_read_int(&out);
        void *p = proto_read(&out, &len);
        if (p == NULL || len <= 0 || pos + (uint32_t)len > size)
            break;
        memcpy(out_buf + pos, p, (size_t)len);
        pos += (uint32_t)len;
        if (lens != NULL)
            lens[count] = (uint32_t)len;
        void *ap = proto_read(&out, &alen);
        if (addrs != NULL && addr_lens != NULL && ap != NULL) {
            uint32_t n = addr_lens[count] < alen ? addr_lens[count] : alen;
            memcpy(&addrs[count], ap, n);
            addr_lens[count] = alen;
        }
        count++;
        if (count >= max)
            break;
    }
    PF->clear(&in);
    PF->clear(&out);
    return count;
}

/* One kernel operation per vector preserves datagram boundaries. */
static int local_vector_io(int fd, const struct msghdr* msg, int flags, struct msghdr* out) {
    if(!msg || msg->msg_iovlen < 0 || msg->msg_iovlen > 1024 ||
            (msg->msg_iovlen && !msg->msg_iov)) return px_fail(EINVAL);
    if(!out && msg->msg_name) return px_fail(ENOTSUP);
    if(flags & ~(MSG_DONTWAIT | (out ? MSG_PEEK : MSG_NOSIGNAL)))
        return px_fail(ENOTSUP);
    px_req_t q = {.handle=px_local(fd),
        .flags=(flags & MSG_DONTWAIT ? PX_NONBLOCK : 0) | (flags & MSG_PEEK ? PX_PEEK : 0)};
    if(out) {
        if(out->msg_control && out->msg_controllen >= CMSG_LEN(sizeof(int)))
            q.flags |= PX_RIGHT;
    } else if(msg->msg_controllen) {
        struct cmsghdr c;
        if(!msg->msg_control || msg->msg_controllen < CMSG_LEN(sizeof(int)) ||
                msg->msg_controllen > CMSG_SPACE(sizeof(int))) return px_fail(EINVAL);
        memcpy(&c, msg->msg_control, sizeof(c));
        if(c.cmsg_level != SOL_SOCKET || c.cmsg_type != SCM_RIGHTS ||
                c.cmsg_len != CMSG_LEN(sizeof(int))) return px_fail(ENOTSUP);
        int fd_to_send;
        memcpy(&fd_to_send, CMSG_DATA(msg->msg_control), sizeof(int));
        q.mode = px_local(fd_to_send);
        if(!q.mode) return px_fail(EBADF);
        q.flags |= PX_RIGHT;
    }
    size_t n = 0;
    for(int i=0; i<msg->msg_iovlen; i++) {
        struct iovec v = msg->msg_iov[i];
        if(v.iov_len && !v.iov_base) return px_fail(EFAULT);
        if(v.iov_len > 0x7fffffffU-n) return px_fail(EMSGSIZE);
        n += v.iov_len;
    }
    if(n > 16384) n = 16384;
    char* data = malloc(n ? n : 1);
    if(!data) return px_fail(ENOMEM);
    q.data = (ewokos_addr_t)data;
    q.length = n;
    int rc = out ? px_call(PX_RECV, &q, NULL) : (int)n;
    if(rc >= 0) {
        size_t pos = 0;
        for(int i=0; i<msg->msg_iovlen && pos < (size_t)rc; i++) {
            struct iovec v = msg->msg_iov[i];
            size_t part = v.iov_len < rc-pos ? v.iov_len : rc-pos;
            if(!part) continue;
            if(out) memcpy(v.iov_base, data+pos, part);
            else memcpy(data+pos, v.iov_base, part);
            pos += part;
        }
        if(out) {
            out->msg_flags = q.size > (unsigned)rc ? MSG_TRUNC : 0;
            unsigned capacity = out->msg_controllen;
            out->msg_controllen = 0;
            if(q.mode) {
                int received = q.mode == (unsigned)-1 ? -1 : px_adopt(q.mode);
                if(received < 0) out->msg_flags |= MSG_CTRUNC;
                else {
                    struct cmsghdr c = {CMSG_LEN(sizeof(int)), SOL_SOCKET, SCM_RIGHTS};
                    unsigned used = CMSG_SPACE(sizeof(int));
                    if(used > capacity) used = capacity;
                    memset(out->msg_control, 0, used);
                    memcpy(out->msg_control, &c, sizeof(c));
                    memcpy(CMSG_DATA(out->msg_control), &received, sizeof(received));
                    out->msg_controllen = used;
                }
            }
            if(out->msg_name && getpeername(fd, out->msg_name, &out->msg_namelen))
                out->msg_namelen = 0;
        } else rc = px_call(PX_SEND, &q, NULL);
    }
    free(data);
    return rc;
}

static int vector_io(int fd, const struct msghdr* msg, int flags, struct msghdr* out) {
    if(px_local(fd)) return local_vector_io(fd, msg, flags, out);
    if(!msg || msg->msg_iovlen < 0 || msg->msg_iovlen > 1024 ||
            (msg->msg_iovlen && !msg->msg_iov)) { errno = EINVAL; return -1; }
    if(!out && msg->msg_controllen) { errno = ENOTSUP; return -1; }
    size_t n = 0;
    for(int i=0; i<msg->msg_iovlen; i++) {
        struct iovec v = msg->msg_iov[i];
        if(v.iov_len && !v.iov_base) { errno = EFAULT; return -1; }
        if(v.iov_len > 0x7fffffffU-n) { errno = EMSGSIZE; return -1; }
        n += v.iov_len;
    }
    char* data = malloc(n ? n : 1);
    if(!data) { errno = ENOMEM; return -1; }
    int rc = (int)n;
    if(out) {
        if(out->msg_name)
            rc = recvfrom(fd, data, n, flags, out->msg_name, &out->msg_namelen);
        else rc = recv(fd, data, n, flags);
    }
    if(rc >= 0) {
        size_t pos = 0;
        for(int i=0; i<msg->msg_iovlen && pos < (size_t)rc; i++) {
            struct iovec v = msg->msg_iov[i];
            size_t part = v.iov_len < rc-pos ? v.iov_len : rc-pos;
            if(!part) continue;
            if(out) memcpy(v.iov_base, data+pos, part);
            else memcpy(data+pos, v.iov_base, part);
            pos += part;
        }
        if(out) {
            out->msg_flags = 0;
            out->msg_controllen = 0;
        } else if(msg->msg_name)
            rc = sendto(fd, data, n, flags, msg->msg_name, msg->msg_namelen);
        else rc = send(fd, data, n, flags);
    }
    free(data);
    return rc;
}

int32_t sendmsg (int fd, const struct msghdr *message,int flags){
    return vector_io(fd, message, flags, NULL);
}

int32_t recvmsg (int fd, struct msghdr *message, int flags){
    return vector_io(fd, message, flags, message);
}

int getsockopt (int fd, int level, int optname, void * optval, uint32_t * optlen)
{
    if(px_local(fd)) {
        if(level != SOL_SOCKET || (optname != SO_TYPE && optname != SO_ERROR))
            return px_fail(ENOTSUP);
        if(!optval || !optlen || *optlen < sizeof(int)) return px_fail(EINVAL);
        px_req_t q = {.handle=px_local(fd)};
        int value = optname == SO_TYPE ? px_call(PX_CHECK, &q, NULL) : 0;
        if(value < 0) return -1;
        memcpy(optval, &value, sizeof(value));
        *optlen = sizeof(value);
        return 0;
    }

    int ret;
    proto_t in, out;
    fsinfo_t info;
    if(vfs_get_by_fd(fd, &info) != 0)
        { errno = EBADF; return -1; }

    PF->init(&in)->addi(&in, level)->addi(&in, optname)->addi(&in, *optlen);
    PF->init(&out);
    ret = do_vfs_fcntl(fd, SOCK_GETOPT, &in, &out);
    if(ret == 0) {
        ret = proto_read_int(&out);
        if(ret == 0) {
            int returned_len = proto_read_int(&out);
            if(returned_len > 0) {
                proto_read_to(&out, optval, returned_len);
                *optlen = returned_len;
            }
        } else ret = sock_fail(ret, ENOPROTOOPT);
    }
    PF->clear(&in);
    PF->clear(&out);
    return ret;
}

int setsockopt (int fd, int level, int optname,
               const void *optval, uint32_t optlen){
    if(px_local(fd)) return px_fail(ENOTSUP);

    int ret;
    proto_t in,out;
    fsinfo_t info;
    if(vfs_get_by_fd(fd, &info) != 0)
        { errno = EBADF; return -1; }

    /* Keep netd's SO_REUSEADDR and TCP_NODELAY handling. Other advisory
     * tuning options are accepted for libuv on the IPv4 stack. */
    if(level == SOL_SOCKET && (optname == SO_REUSEPORT || optname == SO_KEEPALIVE ||
            optname == SO_BROADCAST || optname == SO_LINGER ||
            optname == SO_RCVBUF || optname == SO_SNDBUF))
        return 0;
    if(level == IPPROTO_TCP && (optname == TCP_KEEPIDLE ||
            optname == TCP_KEEPINTVL || optname == TCP_KEEPCNT))
        return 0;

    PF->init(&in)->addi(&in, level)->addi(&in, optname)->add(&in, optval, optlen);
    PF->init(&out);
    ret = do_vfs_fcntl(fd, SOCK_SETOPT, &in , &out);
    if(ret == 0) {
        ret = proto_read_int(&out);
        if(ret < 0) ret = sock_fail(ret, ENOPROTOOPT);
    }
    PF->clear(&in);
    PF->clear(&out);

    return ret;
}

int listen (int fd, int n){
    if(px_local(fd)) {
        px_req_t q = {.handle=px_local(fd), .count=n > 0 ? n : 1};
        return px_call(PX_LISTEN, &q, NULL);
    }

    int ret;
    proto_t in,out;
    PF->init(&in)->addi(&in, n);
    PF->init(&out);
    ret = do_vfs_fcntl(fd, SOCK_LISTEN, &in , &out);
    if(ret == 0) {
        ret = proto_read_int(&out);
        if(ret < 0) ret = sock_fail(ret, EINVAL);
    }
    PF->clear(&in);
    PF->clear(&out);

    return ret;
}

int accept (int fd, struct sockaddr* addr,uint32_t * addr_len){
    if(px_local(fd)) {
        if(addr && !addr_len) return px_fail(EFAULT);
        px_req_t q = {.handle=px_local(fd)};
        if(px_call(PX_ACCEPT, &q, NULL)) return -1;
        int client = px_adopt(q.other);
        if(client >= 0 && addr && getpeername(client, addr, addr_len)) *addr_len = 0;
        return client;
    }

    int ret;
    proto_t in,out;
    fsinfo_t info;
    if(vfs_get_by_fd(fd, &info) != 0) {
        errno = EBADF;
        return -1;
    }

    PF->init(&out);
    ret = do_vfs_fcntl(fd, SOCK_ACCEPT, NULL , &out);
    if(ret != 0) {
        /*
         * EAGAIN/EINPROGRESS is the normal non-blocking result and must not
         * spam the kernel log on every event-loop iteration.
         */
        if(errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR &&
                errno != EINPROGRESS) {
            slog("socket: accept fcntl failed fd=%d ret=%d node=%u errno=%d\n",
                    fd, ret, info.node, errno);
        }
        PF->clear(&out);
        return -1;
    }
    ret = proto_read_int(&out);
    if(ret < 0) {
        int sock_errno = proto_read_int(&out);
        if(sock_errno != 0)
            errno = sock_errno;
        if(errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            slog("socket: accept result failed fd=%d ret=%d out_size=%u node=%u errno=%d\n",
                    fd, ret, (unsigned int)out.size, info.node, errno);
        ret = sock_fail(ret, EIO);
        PF->clear(&out);
        return ret;
    }
    if(addr != NULL && addr_len != NULL) {
        proto_read_to(&out, addr, *addr_len);
    }
    PF->clear(&out);
    int accept_fd = open("/dev/net0", 0);
    if(accept_fd < 0) {
        slog("socket: accept open link fd failed listen_fd=%d sock=%d node=%u err=%d\n",
                fd, ret, info.node, errno);
        return -1;
    }

    PF->init(&in)->addi(&in, ret);
    PF->init(&out);
    ret = do_vfs_fcntl(accept_fd, SOCK_LINK, &in , &out);
    if(ret != 0) {
        int saved_errno = errno != 0 ? errno : EIO;
        slog("socket: accept link failed listen_fd=%d accept_fd=%d sock=%d ret=%d node=%u\n",
                fd, accept_fd, proto_read_int(&in), ret, info.node);
        PF->clear(&in);
        PF->clear(&out);
        close(accept_fd);
        errno = saved_errno;
        return -1;
    }
    ret = proto_read_int(&out);
    PF->clear(&in);
    PF->clear(&out);
    if (ret != 0) {
        int saved_errno = (ret == -17) ? EBADF : EIO;
        close(accept_fd);
        errno = saved_errno;
        return -1;
    }

    return accept_fd;
}

int shutdown (int fd, int how){
    if(px_local(fd)) {
        if(how < SHUT_RD || how > SHUT_RDWR) return px_fail(EINVAL);
        px_req_t q = {.handle=px_local(fd), .flags=how == SHUT_RD ? PX_READ :
            how == SHUT_WR ? PX_WRITE : PX_READ|PX_WRITE};
        return px_call(PX_SHUT, &q, NULL);
    }

    /*
     * EwokOS has no half-close: netd's SOCK_CLOSE detaches the socket from
     * the task and fully closes the stack pcb while the vfs fd stays open,
     * so any later read()/write() on that fd fails with EBADF.  Mapping
     * shutdown(SHUT_WR) onto it truncates in-flight responses -- lighttpd
     * shuts the write side after queueing the response body and then drains
     * the read side, which would die on EBADF before the body goes out.
     * Report ENOSYS instead so callers fall back to a plain close() once
     * they are done (tcp_close still sends a graceful FIN).
     */
    (void)fd;
    (void)how;
    errno = ENOSYS;
    return -1;
}

// DNS-related structures
struct dns_header {
    uint16_t id;
    uint16_t flags;
    uint16_t qdcount;
    uint16_t ancount;
    uint16_t nscount;
    uint16_t arcount;
} __attribute__((packed));

struct dns_question {
    // The domain name portion has variable length and ends with a zero byte.
    // It is followed by the type and class fields.
    uint16_t type;
    uint16_t class;
} __attribute__((packed));

struct dns_rr {
    // The domain name portion has variable length and ends with a zero byte.
    // It is followed by type, class, ttl, rdlength, and rdata.
    uint16_t type;
    uint16_t class;
    uint32_t ttl;
    uint16_t rdlength;
    // The rdata payload has variable length.
} __attribute__((packed));

// Static storage used for gethostbyname() return data.
static struct hostent hostent_result;
static char hostent_name_buf[256];
static char* hostent_name;
static char* hostent_aliases[2];
static struct in_addr hostent_addr;
static char* hostent_addr_list[2];

// Resolve a hostname through the specified DNS server.
static int dns_resolve(const char* domain, struct in_addr* addr, const char* dns_server_ipv4) {
    int sockfd;
    struct sockaddr_in server_addr, from_addr;
    socklen_t from_len;
    uint8_t buf[512];
    int len, i, attempt;
    struct dns_header* header;
    uint8_t* ptr;
    uint16_t qtype, qclass;
    uint16_t ancount, type, class, rdlength;

    // Create a UDP socket.
    sockfd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sockfd < 0) {
        return -1;
    }

    struct timeval timeout;
    timeout.tv_sec = 3; // 3-second timeout
    timeout.tv_usec = 0;
    if (setsockopt(sockfd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0) {
        close(sockfd);
        return -1;
    }

    // Set the DNS server address.
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(53);
    server_addr.sin_addr.s_un.s_addr = inet_addr(dns_server_ipv4);

    // Build the DNS query packet.
    header = (struct dns_header*)buf;
    header->id = htons(12345);
    header->flags = htons(0x0100); // Standard query
    header->qdcount = htons(1);
    header->ancount = 0;
    header->nscount = 0;
    header->arcount = 0;

    // Encode the queried domain name.
    ptr = buf + sizeof(struct dns_header);
    const char* domain_ptr = domain;
    while (*domain_ptr) {
        const char* label_end = strchr(domain_ptr, '.');
        if (label_end) {
            *ptr++ = label_end - domain_ptr;
            memcpy(ptr, domain_ptr, label_end - domain_ptr);
            ptr += label_end - domain_ptr;
            domain_ptr = label_end + 1;
        } else {
            *ptr++ = strlen(domain_ptr);
            memcpy(ptr, domain_ptr, strlen(domain_ptr));
            ptr += strlen(domain_ptr);
            break;
        }
    }
    *ptr++ = 0; // Domain name terminator

    // Append the query type and class.
    qtype = htons(1); // A record
    qclass = htons(1); // IN class
    memcpy(ptr, &qtype, 2);
    ptr += 2;
    memcpy(ptr, &qclass, 2);
    ptr += 2;

    len = ptr - buf;

    for (attempt = 0; attempt < 3; ++attempt) {
        // Send the query.
        if (sendto(sockfd, buf, len, 0, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            close(sockfd);
            return -1;
        }

        // Receive the response.
        from_len = sizeof(from_addr);
        while (1) {
            len = recvfrom(sockfd, buf, sizeof(buf), 0, (struct sockaddr*)&from_addr, &from_len);
            if (len >= 0) {
                break;
            }
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == ETIMEDOUT) {
                break;
            }
            close(sockfd);
            return -1;
        }

        if (len >= 0) {
            break;
        }
    }

    if (len < 0) {
        close(sockfd);
        return -1;
    }

    // Parse the response.
    header = (struct dns_header*)buf;
    ancount = ntohs(header->ancount);

    // Skip the question section.
    ptr = buf + sizeof(struct dns_header);
    while (ptr < buf + len && *ptr) {
        uint8_t label_len = *ptr;
        if (label_len == 0 || ptr + label_len + 1 > buf + len) {
            close(sockfd);
            return -1;
        }
        ptr += label_len + 1;
    }
    if (ptr >= buf + len) {
        close(sockfd);
        return -1;
    }
    ptr += 1; // Skip the domain name terminator
    if (ptr + 4 > buf + len) {
        close(sockfd);
        return -1;
    }
    // Validate the question type and class.
    qtype = ntohs(*(uint16_t*)ptr);
    qclass = ntohs(*(uint16_t*)(ptr + 2));
    ptr += 4; // Skip type and class

    // Parse the answer section.
    for (i = 0; i < ancount; i++) {
        // Skip the domain name, which may use compressed encoding.
        while (ptr < buf + len) {
            if (ptr >= buf + len) {
                close(sockfd);
                return -1;
            }
            if (*ptr == 0) {
                ptr += 1;
                break;
            }
            if ((*ptr & 0xc0) == 0xc0) {
                // Compressed name format, skip the 2-byte pointer.
                if (ptr + 2 > buf + len) {
                    close(sockfd);
                    return -1;
                }
                ptr += 2;
                break;
            }
            uint8_t label_len = *ptr;
            if (label_len == 0 || ptr + label_len + 1 > buf + len) {
                close(sockfd);
                return -1;
            }
            ptr += label_len + 1;
        }

        // Read type, class, ttl, and rdlength.
        if (ptr + 10 > buf + len) {
            close(sockfd);
            return -1;
        }
        // Read through properly aligned temporaries.
        uint16_t type_val = *(uint16_t*)ptr;
        type = ntohs(type_val);
        ptr += 2;
        uint16_t class_val = *(uint16_t*)ptr;
        class = ntohs(class_val);
        ptr += 2;
        ptr += 4; // Skip ttl
        uint16_t rdlength_val = *(uint16_t*)ptr;
        rdlength = ntohs(rdlength_val);
        ptr += 2;

        // Extract the IPv4 address from an A record.
        if (type == 1 && class == 1 && rdlength == 4) {
            if (ptr + 4 > buf + len) {
                close(sockfd);
                return -1;
            }
            memcpy(&addr->s_un.s_addr, ptr, 4);
            close(sockfd);
            return 0;
        }

        if (ptr + rdlength > buf + len) {
            close(sockfd);
            return -1;
        }
        ptr += rdlength;
    }

    close(sockfd);
    return -1;
}

in_addr_t inet_addr(const char *cp) {
    struct in_addr addr;
    if (inet_pton(AF_INET, cp, &addr) == 1) {
        return addr.s_un.s_addr;
    }
    return INADDR_NONE;
}

/*
 * inet_aton -- classic BSD parser: dotted quad plus the legacy shorthand
 * forms (a, a.b, a.b.c) with decimal/octal/hex parts.  Returns 1 on
 * success and stores the address in network byte order, 0 on failure
 * (it does not touch errno, unlike inet_pton).
 */
int inet_aton(const char *cp, struct in_addr *inp) {
    if (cp == NULL || inp == NULL)
        return 0;
    if (inet_pton(AF_INET, cp, inp) == 1)
        return 1;

    uint32_t parts[4];
    int nparts = 0;
    const char *p = cp;
    while (nparts < 4) {
        char *end;
        unsigned long v = strtoul(p, &end, 0);
        if (end == p)
            return 0;
        parts[nparts++] = (uint32_t)v;
        if (*end == 0)
            break;
        if (*end != '.')
            return 0;
        p = end + 1;
        if (nparts == 4)
            return 0; /* trailing dot / fifth part */
    }

    uint32_t addr;
    switch (nparts) {
    case 1:
        addr = parts[0];
        break;
    case 2:
        if (parts[0] > 0xff || parts[1] > 0xffffff)
            return 0;
        addr = (parts[0] << 24) | parts[1];
        break;
    case 3:
        if (parts[0] > 0xff || parts[1] > 0xff || parts[2] > 0xffff)
            return 0;
        addr = (parts[0] << 24) | (parts[1] << 16) | parts[2];
        break;
    case 4:
        if (parts[0] > 0xff || parts[1] > 0xff ||
            parts[2] > 0xff || parts[3] > 0xff)
            return 0;
        addr = (parts[0] << 24) | (parts[1] << 16) |
               (parts[2] << 8) | parts[3];
        break;
    default:
        return 0;
    }
    inp->s_un.s_addr = htonl(addr);
    return 1;
}

/* Legacy resolver error variable (netdb.h). */
int h_errno = 0;

/*
 * Reverse lookups are not implemented by the EwokOS DNS client (forward
 * queries only).  Report HOST_NOT_FOUND so callers fall back to numeric
 * addresses instead of blocking on a nonexistent PTR path.
 */
struct hostent *gethostbyaddr(const void *addr, socklen_t len, int type){
    (void)addr;
    (void)len;
    (void)type;
    h_errno = HOST_NOT_FOUND;
    return NULL;
}

struct hostent *gethostbyname(const char *name){
    int last_errno = 0;
    // Validate input arguments.
    if (name == NULL) {
        errno = EINVAL;
        return NULL;
    }

    // First try to parse the input as an IPv4 literal.
    if (inet_pton(AF_INET, name, &hostent_addr) == 1) {
        // Parsed successfully as an IPv4 address.
        strncpy(hostent_name_buf, name, sizeof(hostent_name_buf));
        hostent_name_buf[sizeof(hostent_name_buf) - 1] = '\0';
        hostent_name = hostent_name_buf;
        hostent_aliases[0] = NULL;
        hostent_aliases[1] = NULL;
        hostent_addr_list[0] = (char*)&hostent_addr;
        hostent_addr_list[1] = NULL;

        hostent_result.h_name = hostent_name;
        hostent_result.h_aliases = hostent_aliases;
        hostent_result.h_addrtype = AF_INET;
        hostent_result.h_length = sizeof(struct in_addr);
        hostent_result.h_addr_list = hostent_addr_list;
        return &hostent_result;
    }

    int num = 2;
    const char* dns_servers[] = {
            "223.5.5.5", //ali-cloud
            "8.8.8.8" //google
        };

    for(int i=0; i<num; i++) {
        if (dns_resolve(name, &hostent_addr, dns_servers[i]) == 0) {
            strncpy(hostent_name_buf, name, sizeof(hostent_name_buf));
            hostent_name_buf[sizeof(hostent_name_buf) - 1] = '\0';
            hostent_name = hostent_name_buf;
            hostent_aliases[0] = NULL;
            hostent_aliases[1] = NULL;
            hostent_addr_list[0] = (char*)&hostent_addr;
            hostent_addr_list[1] = NULL;

            hostent_result.h_name = hostent_name;
            hostent_result.h_aliases = hostent_aliases;
            hostent_result.h_addrtype = AF_INET;
            hostent_result.h_length = sizeof(struct in_addr);
            hostent_result.h_addr_list = hostent_addr_list;
            return &hostent_result;
        }
        last_errno = errno;
    }

    // Resolution failed.
    errno = last_errno != 0 ? last_errno : ENOENT;
    return NULL;
}

static int addrinfo_service(const char *service, int flags,
                            uint16_t *port, int *protocol) {
    char *end;
    unsigned long value;

    *protocol = 0;
    if (service == NULL || *service == '\0') {
        *port = 0;
        return 0;
    }
    if (!(flags & AI_NUMERICSERV)) {
        struct service_ent {
            const char *name;
            uint16_t port;
            int protocol;
        };
        static const struct service_ent services[] = {
            { "domain", 53, IPPROTO_UDP },
            { "ftp", 21, IPPROTO_TCP },
            { "git", 9418, IPPROTO_TCP },
            { "http", 80, IPPROTO_TCP },
            { "https", 443, IPPROTO_TCP },
            { "ssh", 22, IPPROTO_TCP },
            { "telnet", 23, IPPROTO_TCP }
        };
        size_t i;

        for (i = 0; i < sizeof(services) / sizeof(services[0]); i++) {
            if (strcmp(service, services[i].name) == 0) {
                *port = services[i].port;
                *protocol = services[i].protocol;
                return 0;
            }
        }
    }

    errno = 0;
    value = strtoul(service, &end, 10);
    if (errno || end == service || *end != '\0' || value > 65535)
        return EAI_SERVICE;
    *port = (uint16_t)value;
    return 0;
}

static int addrinfo_append(struct addrinfo **list, struct in_addr address,
                           uint16_t port, int socktype, int protocol,
                           const char *canonname) {
    struct addrinfo *entry = calloc(1, sizeof(*entry));
    struct sockaddr_in *in = calloc(1, sizeof(*in));

    if (entry == NULL || in == NULL) {
        free(entry);
        free(in);
        return EAI_MEMORY;
    }
    entry->ai_family = AF_INET;
    entry->ai_socktype = socktype;
    entry->ai_protocol = protocol;
    entry->ai_addrlen = sizeof(*in);
    entry->ai_addr = (struct sockaddr *)in;
    in->sin_family = AF_INET;
    in->sin_port = htons(port);
    in->sin_addr = address;
    if (canonname != NULL) {
        size_t len = strlen(canonname) + 1;
        entry->ai_canonname = malloc(len);
        if (entry->ai_canonname == NULL) {
            free(in);
            free(entry);
            return EAI_MEMORY;
        }
        memcpy(entry->ai_canonname, canonname, len);
    }
    entry->ai_next = *list;
    *list = entry;
    return 0;
}

void freeaddrinfo(struct addrinfo *res) {
    while (res != NULL) {
        struct addrinfo *next = res->ai_next;
        free(res->ai_addr);
        free(res->ai_canonname);
        free(res);
        res = next;
    }
}

int getaddrinfo(const char *node, const char *service,
                const struct addrinfo *hints, struct addrinfo **res) {
    struct in_addr address;
    struct hostent *host;
    uint16_t port;
    int flags = hints != NULL ? hints->ai_flags : 0;
    int family = hints != NULL ? hints->ai_family : AF_UNSPEC;
    int socktype = hints != NULL ? hints->ai_socktype : 0;
    int protocol = hints != NULL ? hints->ai_protocol : 0;
    int service_protocol;
    int ret;

    if (res == NULL || (node == NULL && service == NULL))
        return EAI_NONAME;
    *res = NULL;
    if (family != AF_UNSPEC && family != AF_INET)
        return EAI_FAMILY;
    if (socktype != 0 && socktype != SOCK_STREAM && socktype != SOCK_DGRAM)
        return EAI_SOCKTYPE;
    if (protocol != 0 && protocol != IPPROTO_TCP && protocol != IPPROTO_UDP)
        return EAI_SERVICE;
    ret = addrinfo_service(service, flags, &port, &service_protocol);
    if (ret != 0)
        return ret;
    if (protocol != 0 && service_protocol != 0 && protocol != service_protocol)
        return EAI_SERVICE;
    if (protocol == 0)
        protocol = service_protocol;
    if (socktype == SOCK_STREAM && protocol == IPPROTO_UDP)
        return EAI_SOCKTYPE;
    if (socktype == SOCK_DGRAM && protocol == IPPROTO_TCP)
        return EAI_SOCKTYPE;

    if (node == NULL) {
        address.s_un.s_addr = (flags & AI_PASSIVE) ? INADDR_ANY : htonl((in_addr_t)0x7f000001);
    } else if (inet_pton(AF_INET, node, &address) != 1) {
        if (flags & AI_NUMERICHOST)
            return EAI_NONAME;
        host = gethostbyname(node);
        if (host == NULL || host->h_addrtype != AF_INET ||
            host->h_length != sizeof(address) || host->h_addr_list[0] == NULL)
            return EAI_NONAME;
        memcpy(&address, host->h_addr_list[0], sizeof(address));
    }

    if ((socktype == 0 || socktype == SOCK_STREAM) &&
        (protocol == 0 || protocol == IPPROTO_TCP)) {
        ret = addrinfo_append(res, address, port, SOCK_STREAM, IPPROTO_TCP,
                              (flags & AI_CANONNAME) ? node : NULL);
        if (ret != 0) {
            freeaddrinfo(*res);
            *res = NULL;
            return ret;
        }
    }
    if ((socktype == 0 || socktype == SOCK_DGRAM) &&
        (protocol == 0 || protocol == IPPROTO_UDP)) {
        ret = addrinfo_append(res, address, port, SOCK_DGRAM, IPPROTO_UDP,
                              (flags & AI_CANONNAME) ? node : NULL);
        if (ret != 0) {
            freeaddrinfo(*res);
            *res = NULL;
            return ret;
        }
    }
    return *res != NULL ? 0 : EAI_SOCKTYPE;
}

const char *gai_strerror(int errcode) {
    switch (errcode) {
    case 0: return "success";
    case EAI_BADFLAGS: return "invalid flags";
    case EAI_NONAME: return "name or service not known";
    case EAI_AGAIN: return "temporary name resolution failure";
    case EAI_FAIL: return "name resolution failure";
    case EAI_FAMILY: return "address family not supported";
    case EAI_SOCKTYPE: return "socket type not supported";
    case EAI_SERVICE: return "service not supported for socket type";
    case EAI_MEMORY: return "out of memory";
    case EAI_OVERFLOW: return "buffer too small";
    default: return "unknown name resolution error";
    }
}

int getnameinfo(const struct sockaddr *addr, socklen_t addrlen,
                char *host, socklen_t hostlen,
                char *serv, socklen_t servlen, int flags) {
    const struct sockaddr_in *in;

    if (addr == NULL || addrlen < sizeof(struct sockaddr_in) ||
        addr->sa_family != AF_INET)
        return EAI_FAMILY;
    in = (const struct sockaddr_in *)addr;
    if (host != NULL) {
        if (!(flags & NI_NUMERICHOST))
            return EAI_NONAME;
        if (inet_ntop(AF_INET, &in->sin_addr, host, hostlen) == NULL)
            return EAI_OVERFLOW;
    }
    if (serv != NULL) {
        int len;
        if (!(flags & NI_NUMERICSERV))
            return EAI_NONAME;
        len = snprintf(serv, servlen, "%u", (unsigned)ntohs(in->sin_port));
        if (len < 0 || (socklen_t)len >= servlen)
            return EAI_OVERFLOW;
    }
    return 0;
}
