#include <fcntl.h>
#include <ewoksys/syscall.h>
#include <ewoksys/proc.h>
#include <ewoksys/ipc.h>
#include <ewoksys/proc.h>
#include <ewoksys/vfsc.h>
#include <ewoksys/vfs.h>
#include <stddef.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>

//int fcntl(int fd, int cmd, int data) {
int fcntl(int fd, int cmd, ...) {
    /*
    int res = -1;
    proto_t in, out;
    PF->init(&out);

    if(cmd == F_GETFL) {
        PF->init(&in)->addi(&in, fd);
        if(ipc_call(get_vfsd_pid(), VFS_GET_FLAGS, &in, &out) == 0) {
            if(proto_read_int(&out) == 0)
                res = proto_read_int(&out);
        }
    }
    else if(cmd == F_SETFL) {
        PF->init(&in)->addi(&in, fd)->addi(&in, data);
        if(ipc_call(get_vfsd_pid(), VFS_SET_FLAGS, &in, &out) == 0) {
            if(proto_read_int(&out) == 0)
                res = 0;
        }
    }

    PF->clear(&out);
    PF->clear(&in);
    return res;
    */

    if(cmd == F_GETFD) {
        return vfs_get_fd_flags(fd);
    }
    else if(cmd == F_DUPFD || cmd == F_DUPFD_CLOEXEC) {
        va_list args;
        va_start(args, cmd);
        int start = va_arg(args, int);
        va_end(args);
        if(start < 0)
            start = 0;
        for(int to = start; to < MAX_OPEN_FILE_PER_PROC; to++) {
            fsinfo_t info;
            if(vfs_get_by_fd(to, &info) == 0)
                continue; /* fd in use */
            return vfs_dup2(fd, to);
        }
        return -1;
    }
    else if(cmd == F_SETFD) {
        va_list args;
        va_start(args, cmd);
        int flags = va_arg(args, int);
        va_end(args);
        return vfs_set_fd_flags(fd, flags & FD_CLOEXEC);
    }
    else if(cmd == F_GETFL) {
        return vfs_get_flags(fd);
    }
    else if(cmd == F_SETFL) {
    va_list args;
    va_start(args, cmd);
    int flags = va_arg(args, int);
    va_end(args);
        return vfs_set_flags(fd, flags);
    }
    else if(cmd == F_GETLK || cmd == F_SETLK || cmd == F_SETLKW) {
        /* No lock manager in the VFS; see <fcntl.h>. */
        errno = ENOSYS;
        return -1;
    }
    else {
        proto_t in, out;
        PF->init(&in);
        PF->init(&out);

        va_list args;
    va_start(args, cmd);
    int num = va_arg(args, int);
        for(int i=0; i<num; i++) 
            PF->addi(&in, va_arg(args, int));
    va_end(args);

        int res = vfs_fcntl(fd, cmd, &in, &out);
        PF->clear(&in);
        if(res != 0) {
            PF->clear(&out);
            return -1;
        }
        res = proto_read_int(&out);
        PF->clear(&out);
        return res;
    }
    return 0;
}
