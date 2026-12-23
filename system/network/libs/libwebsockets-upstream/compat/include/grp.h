#ifndef LWS_SHIM_GRP_H
#define LWS_SHIM_GRP_H
#include_next <grp.h>
#ifdef __cplusplus
extern "C" {
#endif
int initgroups(const char *user, gid_t group);
int setgroups(size_t size, const gid_t *list);
#ifdef __cplusplus
}
#endif
#endif
