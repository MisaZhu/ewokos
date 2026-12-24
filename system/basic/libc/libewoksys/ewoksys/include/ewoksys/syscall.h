#ifndef SVC_CALL_H
#define SVC_CALL_H

#include <ewoksys/ewokdef.h>
#include <syscalls.h>

/* origin-kernel keeps the upstream kernel; SYS_IPC_MSG's slot is still
 * SYS_RESERVED1 there. Userland IPC paths are adapted in posix_ipc.c. */
#ifndef SYS_IPC_MSG
#define SYS_IPC_MSG SYS_RESERVED1
#endif

#ifdef __cplusplus
extern "C" {
#endif

extern ewokos_addr_t syscall3_raw(int, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t);

#define syscall3(code, arg0, arg1, arg2) syscall3_raw((code), (arg0), (arg1), (arg2))
#define syscall2(code, arg0, arg1) syscall3_raw((code), (arg0), (arg1), 0)
#define syscall1(code, arg0) syscall3_raw((code), (arg0), 0, 0)
#define syscall0(code) syscall3_raw((code), 0, 0, 0)

#ifdef __cplusplus
}
#endif

#endif
