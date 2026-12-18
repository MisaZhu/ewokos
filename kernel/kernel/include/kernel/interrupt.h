#ifndef KINTR_H
#define KINTR_H

#include <stdint.h>
#include <ewokos_config.h>
#include <interrupt.h>
#include <kernel/context.h>
#include <kernel/ipc.h>

struct st_proc;

enum {
	INTR_STATE_IDLE = 0,
	INTR_STATE_START,
	INTR_STATE_WORKING
};

typedef struct {
	ewokos_addr_t entry;
	uint32_t      interrupt;
	ewokos_addr_t data;

	uint32_t      state;
	ewokos_addr_t stack; //mapped stack page
	uint32_t      counter;
	uint8_t       pending;
	uint8_t       restore_pending;
	queue_t       wait_queue;

    ipc_res_t     saved_ipc_res;
	ipc_res_t     ipc_res; //dedicated client reply slot for IPC issued from an interrupt handler
	saved_state_t saved_state;
} proc_interrupt_t;

void interrupt_init(void);

int32_t interrupt_setup(struct st_proc* proc, uint32_t interrupt, ewokos_addr_t entry, ewokos_addr_t data);
void    interrupt_release(struct st_proc* proc);
bool    interrupt_registered(uint32_t irq);
bool    interrupt_owned_by(struct st_proc* owner, uint32_t irq);
void    interrupt_abort_pending(struct st_proc* owner, uint32_t irq);

/* Validation only: setup must not acquire architecture resources. */
int32_t interrupt_setup_arch(struct st_proc* owner, uint32_t irq, ewokos_addr_t entry);
/* Called after all registrations are masked/dropped, before the uuid changes. */
void    interrupt_release_arch(struct st_proc* owner);
/* Quiesce before clearing pending flags or rearming registered lines. */
void    interrupt_timeout_arch(struct st_proc* owner, uint32_t irq);

int32_t interrupt_send(context_t* ctx, uint32_t irq);

int32_t interrupt_soft_send(context_t* ctx, int32_t to_pid, ewokos_addr_t entry, ewokos_addr_t data);

int32_t proc_interrupt_wait(context_t* ctx, struct st_proc* serv_proc, struct st_proc* proc);
struct st_proc* proc_interrupt_wakeup(struct st_proc* serv_proc);
void proc_interrupt_wakeup_all(struct st_proc* serv_proc);

void interrupt_end(context_t* ctx);

#endif
