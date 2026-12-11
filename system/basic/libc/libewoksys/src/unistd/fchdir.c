#include <unistd.h>
#include <errno.h>
#include <ewoksys/vfs.h>

/*
 * fchdir -- change cwd to the directory held open by fd.
 * cored only tracks a path string, so resolve the fd back to its absolute
 * path (parent-chain walk in vfs_fd_fullname) and reuse chdir().
 */
int fchdir(int fd) {
    fsinfo_t info;
    if(vfs_get_by_fd(fd, &info) != 0) {
        errno = EBADF;
        return -1;
    }
    if(!FS_IS_TYPE(info.type, FS_TYPE_DIR)) {
        errno = ENOTDIR;
        return -1;
    }
    char path[FS_FULL_NAME_MAX+1];
    if(vfs_fd_fullname(fd, path, FS_FULL_NAME_MAX+1) != 0) {
        errno = EBADF;
        return -1;
    }
    return chdir(path);
}