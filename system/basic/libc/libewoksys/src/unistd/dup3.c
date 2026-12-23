#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <ewoksys/proc.h>
#include <ewoksys/vfs.h>

int dup3(int oldfd, int newfd, int flags) {
    if ((flags & ~O_CLOEXEC) != 0) {
        errno = EINVAL;
        return -1;
    }
    if (oldfd == newfd) {
        errno = EINVAL;
        return -1;
    }
    if (oldfd < 0 || oldfd >= MAX_OPEN_FILE_PER_PROC ||
            newfd < 0 || newfd >= MAX_OPEN_FILE_PER_PROC) {
        errno = EBADF;
        return -1;
    }
    errno = 0;
    int fd = vfs_dup2(oldfd, newfd);
    if (fd < 0) {
        if (errno == 0)
            errno = EBADF;
        return -1;
    }
    /*
     * vfs_dup2() copies the O_* status flags but starts the target with no
     * fd_flags, which matches dup2()'s "close-on-exec cleared" behaviour.
     * dup3() only has to re-add FD_CLOEXEC when the caller asked for it.
     */
    if ((flags & O_CLOEXEC) != 0) {
        int fdflags = vfs_get_fd_flags(fd);
        if (fdflags < 0 ||
                vfs_set_fd_flags(fd, fdflags | FD_CLOEXEC) != 0) {
            close(fd);
            errno = EBADF;
            return -1;
        }
    }
    return fd;
}

static int pipe2_fail(int pipefd[2]) {
    int saved_errno = errno != 0 ? errno : EIO;
    close(pipefd[0]);
    close(pipefd[1]);
    errno = saved_errno;
    return -1;
}

int pipe2(int result[2], int flags) {
    int pipefd[2];
    if (result == NULL || (flags & ~(O_NONBLOCK | O_CLOEXEC)) != 0) {
        errno = EINVAL;
        return -1;
    }
    errno = 0;
    if (vfs_open_pipe(pipefd) != 0) {
        if (errno == 0)
            errno = EMFILE;
        return -1;
    }

    /*
     * vfs_open_pipe() creates both ends with FD_CLOEXEC already set.  pipe2()
     * must still honour the exact flag word the caller passed: clear both the
     * status and descriptor flags when they were not requested, and add them
     * when they were.
     */
    for (int i = 0; i < 2; i++) {
        int flags_fl = vfs_get_flags(pipefd[i]);
        if (flags_fl < 0) {
            errno = EBADF;
            return pipe2_fail(pipefd);
        }
        flags_fl = (flags & O_NONBLOCK) ? (flags_fl | O_NONBLOCK)
                                        : (flags_fl & ~O_NONBLOCK);
        if (vfs_set_flags(pipefd[i], flags_fl) != 0) {
            errno = EBADF;
            return pipe2_fail(pipefd);
        }

        int fd_flags = vfs_get_fd_flags(pipefd[i]);
        if (fd_flags < 0) {
            errno = EBADF;
            return pipe2_fail(pipefd);
        }
        fd_flags = (flags & O_CLOEXEC) ? (fd_flags | FD_CLOEXEC)
                                       : (fd_flags & ~FD_CLOEXEC);
        if (vfs_set_fd_flags(pipefd[i], fd_flags) != 0) {
            errno = EBADF;
            return pipe2_fail(pipefd);
        }
    }
    result[0] = pipefd[0];
    result[1] = pipefd[1];
    return 0;
}
