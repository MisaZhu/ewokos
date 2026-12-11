#include <unistd.h>
#include <errno.h>

/*
 * EwokOS credentials carry a single gid and no supplementary group list,
 * so there is nothing to set.  Validate the arguments like glibc does and
 * succeed; callers (e.g. lighttpd dropping privileges) treat this as the
 * expected "no supplementary groups" state.
 */
int setgroups(size_t size, const gid_t *list) {
    if(size > 0 && list == NULL) {
        errno = EINVAL;
        return -1;
    }
    (void)list;
    return 0;
}