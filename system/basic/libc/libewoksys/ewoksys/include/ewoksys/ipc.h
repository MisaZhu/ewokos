#ifndef IPC_H
#define IPC_H

#include <ewoksys/proto.h>
#include <ewoksys/ewokdef.h>
#include <procinfo.h>

#ifdef __cplusplus
extern "C" {
#endif


#define 	IPC_PRIVATE 0
#define 	IPC_CREAT   00001000 /* create if key is nonexistent */
#define 	IPC_EXCL    00002000 /* fail if key exists */
#define 	IPC_NOWAIT  00004000 /* return error on wait */
#define 	IPC_DIPC    00010000 /* make it distributed */
#define 	IPC_OWN     00020000 /* this machine is the DIPC owner */
/* shmget flag: request a Non-Cacheable device-backed segment (g2d canvas,
   display framebuffer, dma target). Hardware does no cache maintenance by
   VA, so every alias must be NOCACHE. Default (no flag) is cacheable WRBACK
   for CPU-only segments (piped rings, devcmd IO buffers, xinfo). Mirror of
   kernel/kernel/src/mm/shm.c SHM_NOCACHE. */
#define 	SHM_NOCACHE 0x10000000
#define 	IPC_RMID    0 /* remove resource */
#define 	IPC_SET     1 /* set ipc_perm options */
#define 	IPC_STAT    2 /* get ipc_perm options */
#define 	IPC_INFO    3 /* see ipcs */
/* EwokOS shmctl extensions (kernel/kernel/src/mm/shm.c). */
#define     IPC_DMA_PIN   4 /* hold a DMA segment against free */
#define     IPC_DMA_UNPIN 5 /* release the pin once hardware quiesced */

typedef long int key_t;

typedef void (*ipc_handle_t)(uint32_t ipc_id, void* p);

key_t ftok(const char* fname, int proj_id);

int      ipc_call(int to_pid, int call_id, const proto_t* ipkg, proto_t* opkg);
int      ipc_call_wait(int to_pid, int call_id, const proto_t* ipkg);

/*
 * Capability-addressed call: `slot` is a CAP_EP slot in the caller's cnode;
 * the server pid is read from the cap (SYS_CAP_GET) and the call proceeds
 * as ipc_call. -1 when the slot holds no endpoint cap.
 */
int      ipc_call_cap(int slot, int call_id, const proto_t* ipkg, proto_t* opkg);

/*
 * The same call for a caller that must not hang on its peer: nothing here
 * waits inside the kernel.
 *
 * ipc_call_try() makes one attempt to hand the request over. It returns the
 * request id (>= 0), IPC_ERROR_RETRY when the server cannot take it right
 * now, or another negative value when it never will. reply == false sends a
 * request nobody answers; with reply == true the answer is collected with
 * ipc_reply_try(): 0 once it is in opkg, IPC_ERROR_RETRY while the server has
 * not answered, another negative value when the request is gone.
 * ipc_poll_pause() paces the attempts and returns the time it slept in usec.
 *
 * ipc_call_bounded() puts the three together: 0 on success, IPC_ERROR_RETRY
 * when budget_usec ran out first, another negative value on failure. A
 * request that was already handed over when the budget ran out is still
 * served, its answer is dropped.
 */
#define  IPC_POLL_YIELDS       8
#define  IPC_POLL_STEP_MIN_US  500U
#define  IPC_POLL_STEP_MAX_US  10000U

typedef struct {
uint32_t tries;
uint32_t step;
} ipc_poll_t;

int      ipc_call_try(int to_pid, int call_id, const proto_t* ipkg, bool reply);
int      ipc_reply_try(int to_pid, int ipc_id, proto_t* opkg);
uint32_t ipc_poll_pause(ipc_poll_t* poll);
int      ipc_call_bounded(int to_pid, int call_id, const proto_t* ipkg, proto_t* opkg, uint32_t budget_usec);

void     ipc_ready(void);
int      ipc_wait_ready(int pid);
/*
 * Same as ipc_wait_ready(), but gives up after budget_usec: 0 when ready,
 * -1 when the process died before ready, -2 on timeout (the process is
 * still alive, so the caller can kill it before retrying).
 */
int      ipc_wait_ready_timeout(int pid, uint32_t budget_usec);

int      ipc_disable(void);
void     ipc_enable(void);

#ifdef __cplusplus 
}
#endif

#endif
