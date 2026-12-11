#ifndef EWOKOS_GRP_H
#define EWOKOS_GRP_H

#include <sys/types.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

struct group {
	char *gr_name;
	char *gr_passwd;
	gid_t gr_gid;
	char **gr_mem;
};

struct group *getgrnam(const char *name);
struct group *getgrgid(gid_t gid);
struct group *getgrent(void);
void setgrent(void);
void endgrent(void);
struct group *fgetgrent(FILE *stream);
/* No supplementary groups in EwokOS; initgroups() is a no-op returning 0. */
int initgroups(const char *user, gid_t group);

#ifdef __cplusplus
}
#endif

#endif
