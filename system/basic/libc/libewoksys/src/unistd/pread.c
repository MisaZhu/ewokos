#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/errno.h>
#include <stdbool.h>
#include <ewoksys/vfs.h>

/*
 * pread()/pwrite() are emulated with seek+read/write.  The lock keeps
 * concurrent callers from clobbering each other's offsets.
 */
static pthread_mutex_t pio_lock = PTHREAD_MUTEX_INITIALIZER;

ssize_t pread(int fd, void *buf, size_t count, off_t offset) {
    fsinfo_t info;
    if (offset < 0) {
        errno = EINVAL;
        return -1;
    }
    if (vfs_get_by_fd(fd, &info) != 0) {
        errno = EBADF;
        return -1;
    }
    int flags = vfs_get_flags(fd);
    if (flags == -1)
        return -1;
    if (FS_IS_TYPE(info.type, FS_TYPE_DIR)) {
        errno = EISDIR;
        return -1;
    }
    if (FS_IS_TYPE(info.type, FS_TYPE_PIPE)) {
        /* Pipes have no offset-addressed read. */
        off_t saved;
        ssize_t ret;
        pthread_mutex_lock(&pio_lock);
        saved = lseek(fd, 0, SEEK_CUR);
        if (saved < 0 || lseek(fd, offset, SEEK_SET) < 0) {
            pthread_mutex_unlock(&pio_lock);
            errno = EBADF;
            return -1;
        }
        ret = read(fd, buf, count);
        lseek(fd, saved, SEEK_SET);
        pthread_mutex_unlock(&pio_lock);
        return ret;
    }
    bool block = (flags & O_NONBLOCK) == 0;
    uint32_t req = count > 0x7fffffffu ? 0x7fffffffu : (uint32_t)count;
    for (;;) {
        int res = vfs_pread(fd, &info, buf, req, offset);
        if (res >= 0)
            return (ssize_t)res;
        if (errno != EAGAIN || !block)
            return -1;
        vfs_block_by_fd(fd, VFS_EVT_RD);
    }
}

ssize_t pwrite(int fd, const void *buf, size_t count, off_t offset) {
    off_t saved;
    ssize_t ret;

    if (offset < 0) {
        errno = EINVAL;
        return -1;
    }

    pthread_mutex_lock(&pio_lock);
    saved = lseek(fd, 0, SEEK_CUR);
    if (saved < 0 || lseek(fd, offset, SEEK_SET) < 0) {
        pthread_mutex_unlock(&pio_lock);
        errno = EBADF;
        return -1;
    }
    ret = write(fd, buf, count);
    lseek(fd, saved, SEEK_SET);
    pthread_mutex_unlock(&pio_lock);
    return ret;
}
