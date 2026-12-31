#ifndef SVC_CALL_H
#define SVC_CALL_H

#include <ewoksys/ewokdef.h>
#include <syscalls.h>

#ifdef __cplusplus
extern "C" {
#endif

extern ewokos_addr_t syscall3_raw(int, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t);

#define syscall3(code, arg0, arg1, arg2) syscall3_raw((code), (arg0), (arg1), (arg2))
#define syscall2(code, arg0, arg1) syscall3_raw((code), (arg0), (arg1), 0)
#define syscall1(code, arg0) syscall3_raw((code), (arg0), 0, 0)
#define syscall0(code) syscall3_raw((code), 0, 0, 0)

#ifdef __aarch64__
/* Wider traps for the IPC register fastpath (see ipc_fast.h): syscall5_raw
   carries code + 5 args in x0..x5, syscall7_raw code + 7 args in x0..x7 and
   stores the 4 reply words through its arg3 out pointer. Other arches keep
   the legacy proto_t path (compile-time fallback in ipc_fast.c). */
extern ewokos_addr_t syscall5_raw(int, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t);
extern ewokos_addr_t syscall7_raw(int, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t);
/* IPC_FAST_BUF folded CALL: code + 4 args (x0..x4, x4 = reply proto) + a uid
   out-pointer (x5). Returns the x0 status; stores the x1 uid through x5. */
extern ewokos_addr_t syscall4_raw2(int, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t, ewokos_addr_t);

#define syscall5(code, a0, a1, a2, a3, a4) \
	syscall5_raw((code), (ewokos_addr_t)(a0), (ewokos_addr_t)(a1), (ewokos_addr_t)(a2), (ewokos_addr_t)(a3), (ewokos_addr_t)(a4))
#define syscall7(code, a0, a1, a2, a3, a4, a5, a6) \
	syscall7_raw((code), (ewokos_addr_t)(a0), (ewokos_addr_t)(a1), (ewokos_addr_t)(a2), (ewokos_addr_t)(a3), (ewokos_addr_t)(a4), (ewokos_addr_t)(a5), (ewokos_addr_t)(a6))
#define syscall4_2(code, a0, a1, a2, a3, uid_out) \
	syscall4_raw2((code), (ewokos_addr_t)(a0), (ewokos_addr_t)(a1), (ewokos_addr_t)(a2), (ewokos_addr_t)(a3), (ewokos_addr_t)(uid_out))
#endif

#ifdef __cplusplus
}
#endif

#endif
