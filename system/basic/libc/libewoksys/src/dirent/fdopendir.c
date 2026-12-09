#include <dirent.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <ewoksys/vfs.h>

/*
 * fdopendir -- open a directory stream from an already-open fd.
 * The snapshot-based DIR needs the directory path, so resolve the fd
 * (parent-chain walk) and reuse opendir(); ownership of fd transfers to
 * the stream, closedir() closes it.
 */
DIR* fdopendir(int fd) {
    fsinfo_t info;
    if(vfs_get_by_fd(fd, &info) != 0) {
        errno = EBADF;
        return NULL;
    }
    if(!FS_IS_TYPE(info.type, FS_TYPE_DIR)) {
        errno = ENOTDIR;
        return NULL;
    }
    char path[FS_FULL_NAME_MAX+1];
    if(vfs_fd_fullname(fd, path, FS_FULL_NAME_MAX+1) != 0) {
        errno = EBADF;
        return NULL;
    }
    DIR* dirp = opendir(path);
    if(dirp == NULL)
        return NULL;
    dirp->fd = fd;
    return dirp;
}