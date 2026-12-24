#ifndef PX_USER_H
#define PX_USER_H
#include <ewoksys/posix_ipc.h>
int px_user_call(unsigned op, px_req_t* q, const struct timespec* absolute);
void px_user_on_fork(void);
void px_user_fork_parent(int child_pid);
#endif
