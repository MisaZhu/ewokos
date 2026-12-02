#include <kernel/signal.h>
#include <signals.h>
#include <stddef.h>
#include <kstring.h>
#include <kernel/schedule.h>
#include <kernel/system.h>
#include <kernel/proc.h>
#include <mm/mmu.h>
#include <mm/kalloc.h>

int32_t  proc_signal_setup(ewokos_addr_t entry) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || cproc->space == NULL)
        return -1;
    cproc->space->signal.entry = entry;
    return 0;	
}

/*
 * Returns 0 when the signal was taken (queued, or folded into one that is
 * already on its way), -1 when the target cannot receive it. The caller owns
 * its syscall return value and must write it BEFORE calling with quick set:
 * a quick send may switch away, after which ctx is the target's frame.
 */
int32_t  proc_signal_send(context_t* ctx, proc_t* proc, int32_t sig_no, bool quick) {
    proc_t* cproc = get_current_proc();

    if(sig_no < 0 || sig_no >= SYS_SIG_NUM)
        return -1;

    /*
     * The handler is injected into the MAIN context only (see proc_switch),
     * so a thread pid stands for its owner: saving a thread's state here
     * would later be restored onto the main context.
     */
    proc = proc_get_proc(proc);
    if(proc == NULL || proc->space == NULL ||
            proc->info.state == UNUSED ||
            proc->info.state == ZOMBIE ||
            proc->space->signal.entry == 0) 
        return -1;

    signal_t* sig = &proc->space->signal;
    if(sig->do_switch) {
        /* queued, not injected yet: saved_state already belongs to it. A
         * second save would record the state of a task that is only awake
         * to run the handler. KILL outranks the STOP it catches up with. */
        if(sig_no == SYS_SIG_KILL)
            sig->sig_no = sig_no;
        return 0;
    }

    if(sig->working) {
        /*
         * A handler is running. saved_state still holds the pre-signal scene
         * and must survive, or SYS_SIGNAL_END of the nested handler would
         * resume inside the first one and the first one's END would then
         * restore a wiped snapshot. STOP is already being served; KILL may
         * preempt a handler that never returns, reusing the saved scene.
         */
        if(sig_no != SYS_SIG_KILL || sig->sig_no == SYS_SIG_KILL)
            return 0;
    }
    else {
        proc_save_state(proc, &sig->saved_state, &sig->saved_ipc_res);
    }
    sig->sig_no = sig_no;
    sig->do_switch = true;

    if(quick && cproc != NULL)
        proc_switch_multi_core(ctx, proc, cproc->info.core);
    else
        proc_ready(proc);
    return 0;
}

void proc_signal_end(context_t* ctx) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL) {
        schedule(ctx);
        return;
    }

    /*
     * Only the main context, and only while a handler it was switched into
     * is still open, has a scene to go back to. Anything else - a thread, a
     * second END, a call made outside any handler - would load the cleared
     * snapshot: state UNUSED and an all-zero frame.
     */
    if(cproc->info.type != TASK_TYPE_PROC ||
            cproc->space == NULL ||
            !cproc->space->signal.working) {
        ctx->gpr[0] = (ewokos_addr_t)-1;
        return;
    }

    signal_t* sig = &cproc->space->signal;
    sig->working = false;
    proc_restore_state(ctx, cproc, &sig->saved_state, &sig->saved_ipc_res);
    if(sig->do_switch) {
        /* a KILL caught up with this handler and is not injected yet: it
         * takes over from the scene just restored (the frame itself is
         * captured when proc_switch injects it). */
        proc_save_state(cproc, &sig->saved_state, &sig->saved_ipc_res);
    }
    if(sig->sig_no == SYS_SIG_STOP ||
            sig->sig_no == SYS_SIG_KILL) {
        proc_ready(cproc);
    }
    schedule(ctx);
}
