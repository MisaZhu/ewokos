#ifndef IPC_SERV_H
#define IPC_SERV_H

#include <ewoksys/proto.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ipc_handled_t)(void* p);

#define IPC_SERV_VFS      "ipc_serv.vfs"
#define IPC_SERV_PROC     "ipc_serv.proc"
#define IPC_SERV_LOG      "ipc_serv.log"

int ipc_serv_reg(const char* ipc_serv_id);
int ipc_serv_unreg(const char* ipc_serv_id);
int ipc_serv_get(const char* ipc_serv_id);

typedef void (*ipc_serv_handle_t)(int from_pid, int cmd, proto_t* in, proto_t* out, void* p);
int ipc_serv_run(ipc_serv_handle_t handle,
    ipc_handled_t handled,
    void* p,
    int flags);

/*
 * Register-fastpath server entry (kernel IPC_FAST). The kernel injects the
 * 4 request words plus call_id/client_pid into the entry's registers, so it
 * is an 8-arg C function (aarch64 x0..x7). The handler answers with
 * ipc_fast_reply(uid, r0..r3) and finishes with a plain SYS_IPC_END
 * (ipc_serv_fast_end). `p` is the same server context as ipc_serv_run.
 */
typedef void (*ipc_fast_handle_t)(uint32_t uid, void* p,
    ewokos_addr_t w0, ewokos_addr_t w1, ewokos_addr_t w2, ewokos_addr_t w3,
    int32_t call_id, int32_t client_pid);

int ipc_serv_run_fast(ipc_fast_handle_t handle,
    ipc_handled_t handled,
    void* p,
    int flags);

/*
 * One server, both ABIs: fast tasks (call_id & IPC_FAST) go to fast_handle,
 * everything else runs the legacy GET_ARG/proto/SET_RETURN/END flow with
 * legacy_handle (single-copy direct transfer applies automatically). On
 * non-aarch64 builds fast clients fall back to the legacy proto path, so
 * legacy_handle must also serve the fast-class methods from the payload.
 */
int ipc_serv_run_unified(ipc_fast_handle_t fast_handle,
    ipc_serv_handle_t legacy_handle,
    ipc_handled_t handled,
    void* p,
    int flags);

/* Finish a fast task after ipc_fast_reply (plain SYS_IPC_END). */
void ipc_serv_fast_end(void);

#ifdef __cplusplus 
}
#endif

#endif
