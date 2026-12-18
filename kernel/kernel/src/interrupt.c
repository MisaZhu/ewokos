#include <interrupt.h>
#include <kernel/interrupt.h>
#include <kernel/context.h>
#include <kernel/core.h>
#include <kernel/proc.h>
#include <stddef.h>
#include <kstring.h>
#include <kprintf.h>
#include <kernel/schedule.h>
#include <kernel/irq.h>
#include <kernel/system.h>
#include <mm/mmu.h>
#include <mm/kmalloc.h>

typedef struct interrupt_st {
    int32_t  uuid;
    ewokos_addr_t entry;
    ewokos_addr_t data;
} interrupt_handler_t;

typedef struct {
    interrupt_handler_t handler;
    uint32_t irq;
    bool pending;
} interrupt_item_t;

typedef struct {
    int32_t pid;
    uint32_t uuid;
} interrupt_queue_item_t;

static interrupt_item_t _interrupts[SYS_INT_MAX];

__attribute__((weak)) int32_t interrupt_setup_arch(proc_t* owner, uint32_t irq, ewokos_addr_t entry) {
    (void)owner;
    (void)irq;
    (void)entry;
    return 0;
}

__attribute__((weak)) void interrupt_release_arch(proc_t* owner) {
    (void)owner;
}

__attribute__((weak)) void interrupt_timeout_arch(proc_t* owner, uint32_t irq) {
    (void)owner;
    (void)irq;
}

void interrupt_init(void) {
    memset(&_interrupts, 0, sizeof(interrupt_item_t)*SYS_INT_MAX);	
}

static inline interrupt_item_t* get_interrupt(uint32_t irq) {
    for(uint32_t i=0; i<SYS_INT_MAX; i++) {
        interrupt_item_t* item = &_interrupts[i];
        if(item->irq == irq)
            return item;
    }
    return NULL;
}

/*
 * True for a hardware line that currently has a registration. The paths
 * that unmask a line after serving it ask first: unmasking one that was
 * unregistered in the meantime leaves it firing with no handler.
 */
bool interrupt_registered(uint32_t irq) {
    if(irq == 0 || irq >= IRQ_RAW_TOP)
        return false;
    return get_interrupt(irq) != NULL;
}

bool interrupt_owned_by(proc_t* owner, uint32_t irq) {
    if(owner == NULL || owner->info.uuid == 0 || !interrupt_registered(irq))
        return false;
    interrupt_item_t* item = get_interrupt(irq);
    return item->handler.uuid == (int32_t)owner->info.uuid;
}

/* a registration is live only while the proc that made it is */
static inline bool interrupt_item_owned(interrupt_item_t* item) {
    return item->handler.uuid > 0 &&
            proc_get_by_uuid((uint32_t)item->handler.uuid) != NULL;
}

/* first free slot; failing that, one whose owner is gone */
static interrupt_item_t* interrupt_item_alloc(void) {
    interrupt_item_t* item = get_interrupt(0);
    if(item != NULL)
        return item;
    for(uint32_t i=0; i<SYS_INT_MAX; i++) {
        item = &_interrupts[i];
        if(!interrupt_item_owned(item))
            return item;
    }
    return NULL;
}

int32_t interrupt_setup(proc_t* cproc, uint32_t interrupt, ewokos_addr_t entry, ewokos_addr_t data) {
    /*
     * The handler is injected into the owner's MAIN context (proc_switch),
     * so the registration belongs to the owning proc even when a thread
     * makes the call - a thread uuid here would never be delivered to.
     * irq 0 marks a free slot and cannot be registered; only raw lines
     * (below IRQ_RAW_TOP) are ever dispatched here, and the kernel's own
     * timer/ipi numbers above it must never be masked on a user's behalf.
     */
    proc_t* owner = proc_get_proc(cproc);
    if(owner == NULL || owner->space == NULL ||
            interrupt == 0 || interrupt >= IRQ_RAW_TOP)
        return -1;

    interrupt_item_t* item = get_interrupt(interrupt);
    /* a line somebody else holds is theirs to drop or to re-point */
    if(item != NULL &&
            item->handler.uuid != (int32_t)owner->info.uuid &&
            interrupt_item_owned(item))
        return -1;

    if(entry == 0 && item == NULL)
        return -1;
    if(interrupt_setup_arch(owner, interrupt, entry) != 0)
        return -1;

    if(entry == 0) {//unregister interrupt
        /* nobody is left to serve it: a line that stays enabled keeps
         * firing with no handler to quiet the device */
        irq_disable_arch(interrupt);
        memset(item, 0, sizeof(interrupt_item_t));
    }
    else { //register interrupt
        if(item == NULL)
            item = interrupt_item_alloc();
        if(item == NULL)
            return -1;
        /* the handler stack has to exist before the first irq arrives:
         * irq context cannot back out of a delivery it has no stack for */
        if(!proc_inject_stack_ready(owner, &owner->space->interrupt.stack))
            return -1;
        /* Commit only after validation and stack preparation succeeded. */
        if(item->irq != 0 && item->irq != interrupt)
            irq_disable_arch(item->irq);
        item->irq = interrupt;
        item->handler.uuid = owner->info.uuid;
        item->handler.entry = entry;
        item->handler.data = data;
        item->pending = false;
        irq_enable_core_arch(owner->info.core, interrupt); //TODO
    }
    return 0;
}

/*
 * Drop every registration of a proc that is exiting or replacing its image
 * (exec changes the uuid and the entry no longer means anything). The lines
 * are masked: with nobody to acknowledge the device a level irq would fire
 * back-to-back forever.
 */
void interrupt_release(proc_t* proc) {
    if(proc == NULL || proc->info.uuid == 0)
        return;
    for(uint32_t i=0; i<SYS_INT_MAX; i++) {
        interrupt_item_t* item = &_interrupts[i];
        if(item->irq == 0 || item->handler.uuid != (int32_t)proc->info.uuid)
            continue;
        irq_disable_arch(item->irq);
        memset(item, 0, sizeof(interrupt_item_t));
    }
    interrupt_release_arch(proc);
}

/* Quiesce the device before any pending line can be rearmed. */
void interrupt_abort_pending(proc_t* owner, uint32_t irq) {
    interrupt_timeout_arch(owner, irq);
    if(owner == NULL || owner->info.uuid == 0)
        return;
    for(uint32_t i=0; i<SYS_INT_MAX; i++) {
        interrupt_item_t* item = &_interrupts[i];
        if(item->handler.uuid == (int32_t)owner->info.uuid)
            item->pending = false;
    }
    if(owner->space != NULL)
        owner->space->interrupt.pending = 0;
    for(uint32_t i=0; i<SYS_INT_MAX; i++) {
        interrupt_item_t* item = &_interrupts[i];
        if(item->irq != 0 && item->irq != irq &&
                item->handler.uuid == (int32_t)owner->info.uuid)
            irq_enable_arch(item->irq);
    }
}

/* Start after the completed slot, wrapping once, including that slot last. */
static interrupt_item_t* interrupt_pending_next(proc_t* owner, uint32_t irq) {
    interrupt_item_t* current = get_interrupt(irq);
    uint32_t start = current != NULL ? (uint32_t)(current - _interrupts) : SYS_INT_MAX - 1;
    for(uint32_t i=1; i<=SYS_INT_MAX; i++) {
        interrupt_item_t* item = &_interrupts[(start + i) % SYS_INT_MAX];
        if(item->irq != 0 && item->pending && item->handler.entry != 0 &&
                item->handler.uuid == (int32_t)owner->info.uuid)
            return item;
    }
    return NULL;
}

/*
 * Returns 0 when the interrupt was queued for (or latched on) the target,
 * -1 otherwise. ctx is NOT a syscall frame on the hardware path - it is
 * whatever task the irq happened to interrupt - so nothing here may write a
 * return value into it; the soft-interrupt syscall does that itself.
 */
static int32_t interrupt_send_raw(context_t* ctx, uint32_t interrupt,  interrupt_handler_t* intr) {
    if(intr->uuid <= 0 || intr->entry == 0)
        return -1;

    /* delivery is to the main context only */
    proc_t* proc = proc_get_proc(proc_get_by_uuid(intr->uuid));
    if(proc == NULL || proc->space == NULL ||
            proc->info.state == UNUSED ||
            proc->info.state == ZOMBIE)
        return -1;

    if(proc->space->interrupt.state != INTR_STATE_IDLE) {
        if(interrupt != IRQ_SOFT) {
            interrupt_item_t* item = get_interrupt(interrupt);
            if(item == NULL || item->handler.uuid != (int32_t)proc->info.uuid)
                return -1;
            item->pending = true;
            irq_disable_arch(interrupt);
            proc->space->interrupt.pending = 1;
            return 0;
        }
        return -1;
    }

    if(!proc_inject_stack_ready(proc, &proc->space->interrupt.stack))
        return -1;

    if(interrupt != IRQ_SOFT)
        irq_disable_arch(interrupt);

    proc_save_state(proc, &proc->space->interrupt.saved_state, &proc->space->interrupt.saved_ipc_res);
    proc->space->interrupt.interrupt = interrupt;
    proc->space->interrupt.entry = intr->entry;
    proc->space->interrupt.data = intr->data;
    proc->space->interrupt.state = INTR_STATE_START;
    proc->space->interrupt.counter = 0;
    proc->space->interrupt.pending = 0;
    /* restore_pending stays as it is: if the watchdog just abandoned a
     * handler this proc is still running, proc->ctx holds the scene to
     * resume and the next switch has to drop the live frame first */
    proc_track_interrupt_timeout(proc);

    //if(interrupt != IRQ_SOFT)
        //irq_disable_cpsr(&proc->ctx); //disable interrupt on proc

    /* the interrupted task may already be a zombie (get_current_proc() is
     * NULL then), so the core comes from the cpu, not from the task */
    proc_switch_multi_core(ctx, proc, get_core_id());
    return 0;
}

int32_t  interrupt_send(context_t* ctx, uint32_t interrupt) {
    interrupt_item_t* item = get_interrupt(interrupt);
    if(interrupt == 0 || item == NULL)
        return -1;

    int32_t res = interrupt_send_raw(ctx, interrupt, &item->handler);
    if(res != 0) {
        /*
         * Not deliverable - the owner died or cannot take it. Left enabled,
         * an unacknowledged level irq re-enters the kernel the instant it
         * returns and nothing else runs on this core again. Mask it; a
         * registration without an owner is dropped so the slot can be
         * reused, one with an owner gets the line back on its next setup.
         */
        irq_disable_arch(interrupt);
        if(!interrupt_item_owned(item))
            memset(item, 0, sizeof(interrupt_item_t));
    }
    return res;
}

/*
 * SYS_SOFT_INT. The caller writes its return value (0) before calling: a
 * successful send may switch to the target, after which ctx is not the
 * caller's frame any more. A refusal never switches.
 */
int32_t  interrupt_soft_send(context_t* ctx, int32_t to_pid, ewokos_addr_t entry, ewokos_addr_t data) {
    interrupt_handler_t intr;
    proc_t* proc = proc_get_proc(proc_get(to_pid));
    if(proc == NULL || entry == 0)
        return -1;
    intr.entry = entry;
    intr.uuid = proc->info.uuid;
    intr.data = data;
    return interrupt_send_raw(ctx, IRQ_SOFT, &intr);
}

int32_t proc_interrupt_wait(context_t* ctx, struct st_proc* serv_proc, proc_t* proc) {
    if(serv_proc == NULL || proc == NULL) {
        return -1;
    }

    interrupt_queue_item_t* item = (interrupt_queue_item_t*)kmalloc(sizeof(interrupt_queue_item_t));
    if(item == NULL) {
        return -1;
    }

    item->pid = proc->info.pid;
    item->uuid = proc->info.uuid;
    /*
     * Queue first, then re-check before the actual block. If the interrupt
     * handler finished after sys_ipc_call() observed "busy" but before we
     * entered SYS_BLOCK, we must consume that completed edge here instead of
     * sleeping until a later unrelated interrupt happens to wake us again.
     */
    if(queue_push(&serv_proc->space->interrupt.wait_queue, item) != 0) {
        /* not queued, so not blocked either: the caller retries by itself */
        kfree(item);
        return -1;
    }
    if(serv_proc->space->interrupt.state == INTR_STATE_IDLE) {
        queue_item_t* it = queue_in(&serv_proc->space->interrupt.wait_queue, item);
        if(it != NULL) {
            queue_remove(&serv_proc->space->interrupt.wait_queue, it);
            kfree(item);
        }
        return 1;
    }
    proc_block(ctx, proc);
    return 0;
}

proc_t* proc_interrupt_wakeup(struct st_proc* serv_proc) {
    if(serv_proc == NULL) {
        return NULL;
    }

    interrupt_queue_item_t* item = (interrupt_queue_item_t*)queue_pop(&serv_proc->space->interrupt.wait_queue);
    if(item == NULL) {
        return NULL;
    }

    proc_t* proc = proc_get(item->pid);
    if(proc == NULL || proc->info.uuid != item->uuid) {
        kfree(item);
        return NULL;
    }

    kfree(item);
    proc_wakeup_by(proc, PROC_WAKE_FORCE);
    return proc;
}

void proc_interrupt_wakeup_all(struct st_proc* serv_proc) {
    if(serv_proc == NULL || serv_proc->space == NULL) {
        return;
    }

    while(true) {
        interrupt_queue_item_t* item = (interrupt_queue_item_t*)queue_pop(&serv_proc->space->interrupt.wait_queue);
        if(item == NULL) {
            break;
        }

        proc_t* proc = proc_get(item->pid);
        if(proc == NULL || proc->info.uuid != item->uuid) {
            kfree(item);
            continue;
        }

        kfree(item);
        proc_wakeup_by(proc, PROC_WAKE_FORCE);
    }
}

void interrupt_end(context_t* ctx) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL) {
        schedule(ctx);
        return;
    }

    /*
     * Only the main context, and only while it is inside a handler it was
     * switched into (WORKING), has a saved scene to return to. A thread, a
     * second END, or an END issued outside any handler would reset a state
     * machine that is idle or belongs to a queued request, and restore a
     * snapshot that was never taken.
     */
    if(cproc->info.type != TASK_TYPE_PROC ||
            cproc->space == NULL ||
            cproc->space->interrupt.state != INTR_STATE_WORKING) {
        ctx->gpr[0] = (ewokos_addr_t)-1;
        /* a handler that outlived its watchdog: the scene was already put
         * back into cproc->ctx, let proc_switch() load it now instead of
         * running on in the abandoned handler until the next tick */
        if(cproc->info.type == TASK_TYPE_PROC &&
                cproc->space != NULL &&
                cproc->space->interrupt.restore_pending != 0)
            schedule(ctx);
        return;
    }

    proc_interrupt_t* intr = &cproc->space->interrupt;
    uint32_t interrupt = intr->interrupt;

    intr->state = INTR_STATE_IDLE;
    intr->counter = 0;
    intr->pending = 0;
    intr->restore_pending = 0;
    proc_untrack_interrupt_timeout(cproc);

    proc_restore_state(ctx, cproc, &cproc->space->interrupt.saved_state, &cproc->space->interrupt.saved_ipc_res);
    if(cproc->info.state == READY || cproc->info.state == RUNNING) {
        proc_ready(cproc);
    }

    interrupt_item_t* next = interrupt_pending_next(cproc, interrupt);
    if(next != NULL) {
        uint32_t next_irq = next->irq;
        interrupt_handler_t handler = next->handler;
        next->pending = false;
        if(next_irq != interrupt && interrupt_registered(interrupt))
            irq_enable_arch(interrupt);
        memcpy(&cproc->ctx, ctx, sizeof(context_t));
#ifdef ARCH_FPU_STATE_SIZE
        /*
         * The trap frame's fpu region is uninitialized scratch, so the memcpy
         * left cproc->ctx.fpu holding garbage. Re-capture the live FPU (kernel
         * is -mno-sse, so xmm still holds cproc's user state) so that when
         * cproc resumes after the injected handler its fxrstor loads a valid
         * image rather than faulting on garbage MXCSR.
         */
        arch_fpu_save(cproc->ctx.fpu);
#endif
        proc_save_state(cproc, &intr->saved_state, &intr->saved_ipc_res);
        intr->interrupt = next_irq;
        intr->entry = handler.entry;
        intr->data = handler.data;
        intr->state = INTR_STATE_START;
        intr->counter = 0;
        intr->pending = interrupt_pending_next(cproc, next_irq) != NULL;
        intr->restore_pending = 0;
        proc_track_interrupt_timeout(cproc);
        proc_switch_multi_core(ctx, cproc, cproc->info.core);
        return;
    }

    /* not for a line the handler itself unregistered meanwhile */
    if(interrupt_registered(interrupt)) {
        irq_enable_arch(interrupt);
    }
    intr->entry = 0;
    intr->data = 0;
    intr->interrupt = 0;
    proc_interrupt_wakeup(cproc);
    schedule(ctx);
}
