#ifndef PROC_INFO_H
#define PROC_INFO_H

#include <stdint.h>
#include <stdbool.h>
#include <ewokos_config.h>

#define PROC_INFO_MAX_CMD_LEN 256

enum {
	UNUSED = 0,
	CREATED,
	SLEEPING,
	WAIT,
	BLOCK,
	READY,
	RUNNING,
	ZOMBIE
};

enum {
	TASK_TYPE_PROC = 0,
	TASK_TYPE_THREAD,
	TASK_TYPE_VFORK
};

enum {
	IPC_IDLE = 0,
	IPC_BUSY,
	IPC_RETURN,
	IPC_DISABLED
};


#define IPC_DEFAULT          0x0
#define IPC_NON_BLOCK        0x01
#define IPC_MULTI_TASK       0x02
#define IPC_MULTI_CORE       0x04
/* server-side opt-in: ipc_call to this server needs a CAP_EP cap on it */
#define IPC_CAP_CHECK        0x08
#define IPC_NON_RETURN       0x80000000
#define IPC_LAZY             0x40000000
/* caller-side: never park the caller in the kernel for this request - a
   server that cannot take it answers IPC_ERROR_RETRY, a reply that is not
   there yet answers -1, and the caller polls on its own clock */
#define IPC_NO_WAIT          0x20000000
#define IPC_NON_RETURN_MASK  0x1fffffff

typedef struct {
	uint32_t uuid;
	int32_t  type; 
	uint32_t core;
	int32_t  pid; 
	int32_t  father_pid;
	int32_t  uid; 
	int32_t  gid; 
	int32_t  state; 
	int32_t  wait_for;
	uint32_t start_sec;
	uint32_t run_usec;
	ewokos_addr_t heap_size;
	uint32_t shm_size;
	uint32_t priority;
	char     cmd[PROC_INFO_MAX_CMD_LEN];
} procinfo_t;
	
#endif
