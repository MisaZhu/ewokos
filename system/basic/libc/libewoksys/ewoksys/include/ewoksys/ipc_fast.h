#ifndef IPC_FAST_H
#define IPC_FAST_H

#include <stdint.h>
#include <ewoksys/ewokdef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Register-argument rendezvous IPC (kernel IPC_FAST, see procinfo.h).
 *
 * A fast call carries 4 machine words in syscall registers instead of a
 * proto_t payload and gets its 4 reply words back in registers - no payload
 * copy, no kernel allocation, one blocking rendezvous. The server side is
 * an 8-arg entry (see ipc_serv_run_fast / ipc_serv_run_unified).
 *
 * On aarch64 this is the native register path; on other arches the same
 * API falls back at compile time to a legacy ipc_call with the words
 * packed as a 32-byte proto payload (no IPC_FAST flag), so callers and
 * unified servers stay source-compatible everywhere.
 *
 * Returns 0 with out[] filled, or a negative IPC_ERROR_* status (a server
 * that died / timed out answers IPC_ERROR_NO_READY instead of hanging).
 */
int  ipc_fast_call(int pid, int call_id, const ewokos_addr_t in[4], ewokos_addr_t out[4]);
/* Fire-and-forget variant (IPC_NON_RETURN): 0 once handed over. */
int  ipc_fast_call_nb(int pid, int call_id, const ewokos_addr_t in[4]);
/* Server side: answer the fast task `uid` with 4 words (SYS_IPC_END). */
void ipc_fast_reply(uint32_t uid, ewokos_addr_t r0, ewokos_addr_t r1, ewokos_addr_t r2, ewokos_addr_t r3);

/*
 * Userspace async wrapper: runs the blocking fast call on a fresh thread
 * and invokes cb(status, out, arg) from there (kernel untouched). Returns
 * the thread id, or -1 when the thread could not be created.
 */
typedef void (*ipc_fast_cb_t)(int status, const ewokos_addr_t out[4], void* arg);
int  ipc_fast_call_async(int pid, int call_id, const ewokos_addr_t in[4], ipc_fast_cb_t cb, void* arg);

#ifdef __cplusplus
}
#endif

#endif