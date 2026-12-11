#include <sys/stat.h>
#include <fcntl.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <ewoksys/vfs.h>

/*
 * fstatat -- stat relative to a directory fd.
 * AT_FDCWD and absolute paths go straight to stat(); relative names are
 * resolved against the dirfd's path (parent-chain walk).  The VFS has no
 * symlinks, so AT_SYMLINK_NOFOLLOW needs no special handling;
 * AT_EMPTY_PATH stats the dirfd itself.
 */
int fstatat(int dirfd, const char* name, struct stat* buf, int flags) {
    if(name == NULL || buf == NULL) {
        errno = EINVAL;
        return -1;
    }
    if((flags & AT_EMPTY_PATH) && name[0] == 0)
        return fstat(dirfd, buf);
    if(name[0] == '/' || dirfd == AT_FDCWD)
        return stat(name, buf);

    char dir[FS_FULL_NAME_MAX+1];
    if(vfs_fd_fullname(dirfd, dir, FS_FULL_NAME_MAX+1) != 0) {
        errno = EBADF;
        return -1;
    }
    char path[FS_FULL_NAME_MAX+1];
    size_t dlen = strlen(dir);
    if(dlen + 1 + strlen(name) >= sizeof(path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(path, dir, dlen);
    if(dlen == 0 || path[dlen-1] != '/')
        path[dlen++] = '/';
    strcpy(path + dlen, name);
    return stat(path, buf);
}