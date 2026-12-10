#include <grp.h>

/*
 * initgroups -- populate the supplementary group list from the group
 * database.  EwokOS has no supplementary groups (see setgroups()), so
 * there is nothing to populate; report success.
 */
int initgroups(const char *user, gid_t group) {
    (void)user;
    (void)group;
    return 0;
}