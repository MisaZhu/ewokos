#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <ewoksys/vfs.h>

/* Keep the root as an empty prefix until the final component is known.
 * chdir() can store an unnormalized cwd, so process it just like path. */
static int append_components(char *work, size_t *pos, const char *path) {
    while (*path) {
        while (*path == '/')
            path++;
        const char *comp = path;
        while (*path && *path != '/')
            path++;
        size_t len = path - comp;
        if (!len || (len == 1 && comp[0] == '.'))
            continue;
        if (len == 2 && comp[0] == '.' && comp[1] == '.') {
            while (*pos > 0) {
                (*pos)--;
                if (work[*pos] == '/')
                    break;
            }
            continue;
        }
        if (len >= PATH_MAX - *pos - 1) {
            errno = ENAMETOOLONG;
            return -1;
        }
        work[(*pos)++] = '/';
        memcpy(work + *pos, comp, len);
        *pos += len;
    }
    return 0;
}

/* EwokOS has no symbolic links. Canonicalize first, then verify existence. */
char *realpath(const char *path, char *resolved) {
    char work[PATH_MAX];
    size_t pos = 0;
    fsinfo_t info;

    if (path == NULL || *path == '\0') {
        errno = EINVAL;
        return NULL;
    }
    if (path[0] != '/') {
        char cwd[FS_FULL_NAME_MAX + 1];
        if (!getcwd(cwd, sizeof(cwd)) || append_components(work, &pos, cwd))
            return NULL;
    }
    if (append_components(work, &pos, path))
        return NULL;
    if (!pos)
        work[pos++] = '/';
    work[pos] = '\0';

    /* vfs_get_by_name copies at most FS_FULL_NAME_MAX bytes. */
    if (pos > FS_FULL_NAME_MAX) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    if (vfs_get_by_name(work, &info) != 0) {
        errno = ENOENT;
        return NULL;
    }
    if (!resolved) {
        resolved = malloc(pos + 1);
        if (!resolved) {
            errno = ENOMEM;
            return NULL;
        }
    }
    memcpy(resolved, work, pos + 1);
    return resolved;
}
