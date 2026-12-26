#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/errno.h>
#include <ewoksys/vfs.h>

/*
 * The vfs layer has no truncate protocol.
 * Growing is emulated by appending zero bytes.
 * Shrinking reads the kept prefix, reopens the path with O_TRUNC (both
 * ramfsd and sdfsd/ext3 honor it in their open hooks) and writes the
 * prefix back.  The fd's cached fsinfo is refreshed afterwards so a
 * later SEEK_END on this same fd sees the new size.
 */
static int shrink(int fd, off_t length) {
    fsinfo_t info;
    char path[FS_FULL_NAME_MAX + 1];
    off_t save, got;
    unsigned char *buf;
    int tmp, flags;

    if(vfs_get_by_fd(fd, &info) != 0 ||
            !FS_IS_TYPE(info.type, FS_TYPE_FILE)) {
        errno = EINVAL;
        return -1;
    }
    flags = vfs_get_flags(fd);
    if((flags & (O_WRONLY | O_RDWR)) == 0) {
        errno = EBADF;
        return -1;
    }
    if(vfs_fd_fullname(fd, path, sizeof(path)) != 0) {
        errno = EBADF;
        return -1;
    }

    save = lseek(fd, 0, SEEK_CUR);
    if(save < 0)
        return -1;

    buf = (unsigned char *)malloc(length > 0 ? (size_t)length : 1);
    if(buf == NULL) {
        lseek(fd, save, SEEK_SET);
        errno = ENOMEM;
        return -1;
    }

    /* Read the kept prefix through a separate O_RDONLY fd: POSIX allows
     * ftruncate() on an O_WRONLY descriptor, where read(fd) would fail. */
    got = 0;
    {
        int src = open(path, O_RDONLY);
        if(src < 0) {
            free(buf);
            return -1;
        }
        while(got < length) {
            ssize_t n = read(src, buf + got, (size_t)(length - got));
            if(n < 0) {
                if(errno == EINTR)
                    continue;
                close(src);
                free(buf);
                return -1;
            }
            if(n == 0)
                break;
            got += n;
        }
        close(src);
    }

    tmp = open(path, O_WRONLY | O_TRUNC);
    if(tmp < 0) {
        free(buf);
        lseek(fd, save, SEEK_SET);
        return -1;
    }
    off_t wr = 0;
    while(wr < got) {
        ssize_t n = write(tmp, buf + wr, (size_t)(got - wr));
        if(n <= 0) {
            close(tmp);
            free(buf);
            lseek(fd, save, SEEK_SET);
            return -1;
        }
        wr += n;
    }
    close(tmp);
    free(buf);

    /* The rewrite went through another fd; pull the node's new fsinfo
     * into this fd's cache (vfsd + local) so SEEK_END stays honest. */
    fsinfo_t latest;
    if(vfs_get_by_node(info.node, &latest) == 0)
        vfs_set_by_fd(fd, &latest);

    lseek(fd, save, SEEK_SET); /* ftruncate leaves the offset untouched */
    return 0;
}

int ftruncate(int fd, off_t length) {
    char zero[256];
    off_t cur;

    if (fd < 0 || length < 0) {
        errno = EINVAL;
        return -1;
    }

    cur = lseek(fd, 0, SEEK_END);
    if (cur < 0) {
        errno = EBADF;
        return -1;
    }
    if (length == cur)
        return 0;
    if (length < cur)
        return shrink(fd, length);

    memset(zero, 0, sizeof(zero));
    while (cur < length) {
        size_t chunk = sizeof(zero);
        if ((off_t)chunk > length - cur)
            chunk = (size_t)(length - cur);
        if (write(fd, zero, chunk) != (ssize_t)chunk)
            return -1;
        cur += (off_t)chunk;
    }
    return 0;
}