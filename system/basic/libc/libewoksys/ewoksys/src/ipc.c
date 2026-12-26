#include <ewoksys/ipc.h>
#include <ewoksys/syscall.h>
#include <ewoksys/proc.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* A few immediate retries keep short RPCs off the tick quantum, but no
     * yield phase: a yielding client stays runnable and burns a core the
     * server could use, so past the spin window sleep instead (same policy
     * as semaphore.c "real sleep, no yield-storm").  Sleep unbounded: early
     * boot has busy windows longer than any fixed cap.  Note: the 8gen3
     * boot slowness once attributed to the old yield phase was actually
     * nvme stale-CQE handling (bisect r19-r22); this change is a contention
     * policy choice, not that fix. */
    /*
     * A handler that does real work (a device write of a few KB, a batched
     * socket read) routinely takes longer than a few dozen polls. Giving up
     * after 64 and calling usleep() costs a whole timer tick -- usleep is
     * quantised to the 1024Hz tick, so 500us becomes ~1ms -- which is far more
     * than the handler needed. Spin long enough to cover a normal handler and
     * let the sleeping backoff stay for genuinely slow servers.
     */
    #define IPC_CALL_SPIN_RETRIES  8192

    static inline int ipc_ping(int pid)
    {
        return syscall1(SYS_IPC_PING, (int32_t)pid);
    }

    inline void ipc_ready(void)
    {
        syscall0(SYS_IPC_READY);
    }

    int ipc_wait_ready_timeout(int pid, uint32_t budget_usec)
    {
        procinfo_t info;
        uint32_t waited = 0;

        while (1)
        {
            if (ipc_ping(pid) == 0)
                return 0;
            if (proc_info(pid, &info) != 0 || info.state == UNUSED || info.state == ZOMBIE)
                return -1;
            if (waited >= budget_usec)
                return -2;
            usleep(10000);
            waited += 10000;
        }
    }

    int ipc_wait_ready(int pid)
    {
        procinfo_t info;

        while (1)
        {
            if (ipc_ping(pid) == 0)
                return 0;
            if (proc_info(pid, &info) != 0 || info.state == UNUSED || info.state == ZOMBIE)
                return -1;
            usleep(10000);
        }
    }

    int ipc_disable(void)
    {
        /* Bounded, sleeping retry: a misusing caller (e.g. inside an IPC
         * handler where task_num never drops) must not spin the scheduler
         * nor hang forever. Sleep >=200us so usleep truly blocks (below that
         * it busy-waits), and give up after a cap. */
        int tries = 0;
        while (true)
        {
            int res = syscall0(SYS_IPC_DISABLE);
            if (res == 0)
                break;
            if (++tries > 2000)
                return -1;
            usleep(500);
        }
        return 0;
    }

    void ipc_enable(void)
    {
        syscall0(SYS_IPC_ENABLE);
    }

    inline int ipc_call(int to_pid, int call_id, const proto_t *ipkg, proto_t *opkg)
    {
        if (to_pid < 0)
            return -1;

        int ipc_id = 0;
        uint32_t backoff = 500;
        uint32_t retries = 0;
        while (true) {
            if (opkg == NULL)
                call_id |= IPC_NON_RETURN;
            int res = syscall3(SYS_IPC_CALL, (ewokos_addr_t)to_pid, (ewokos_addr_t)call_id, (ewokos_addr_t)ipkg);

            if (res < 0) {
                if (res == IPC_ERROR_RETRY) {
                    /* Unbounded: early boot has busy windows longer than any
                     * fixed cap (PCIe cold-cycle, NVMe bring-up, the core/vfsd
                     * registration storm); sleeping keeps the client's core
                     * free for the server. */
                    if (++retries > IPC_CALL_SPIN_RETRIES) {
                        usleep(backoff);
                        if (backoff < 20000)
                            backoff *= 2;
                    }
                    continue;
                }
                return res;
            }
            ipc_id = res;
            break;
        }

    if (opkg == NULL) {
            return 0;
    }

        int res = -1;
        PF->clear(opkg);
        uint32_t rbackoff = 500;
        uint32_t rretries = 0;
        while (true) {
            res = syscall3(SYS_IPC_GET_RETURN, (ewokos_addr_t)to_pid, (ewokos_addr_t)ipc_id, (ewokos_addr_t)opkg);
            if(res == 0)
                break;

            if (res == -1) {
                /* retry: unbounded sleeping backoff (see ipc_call above) */
                if (++rretries > IPC_CALL_SPIN_RETRIES) {
                    usleep(rbackoff);
                    if (rbackoff < 20000)
                        rbackoff *= 2;
                }
                continue;
            }

            if (res < 0) // error!
                return -1;

            if (res > 0) //opkg not big enough, must resize it.
                PF->reserve(opkg, res);

            res = syscall3(SYS_IPC_GET_RETURN, (ewokos_addr_t)to_pid, (ewokos_addr_t)ipc_id, (ewokos_addr_t)opkg);
            if (res != 0) //the reply was there a moment ago: anything but 0 is a failure
                res = -1;
            break;
        }
        return res;
    }

    /*
     * Calls for a caller that must not hang on its peer (core and vfsd calling
     * out to servers they do not control). ipc_call() above waits inside the
     * kernel for as long as the server stays disabled, busy or silent, and no
     * user-space budget runs while it does. These carry IPC_NO_WAIT instead:
     * the kernel answers at once and the caller decides how long to go on.
     */
    int ipc_call_try(int to_pid, int call_id, const proto_t *ipkg, bool reply)
    {
        if (to_pid < 0)
            return IPC_ERROR_NO_READY;
        call_id |= IPC_NO_WAIT;
        if (!reply)
            call_id |= IPC_NON_RETURN;
        return syscall3(SYS_IPC_CALL, (ewokos_addr_t)to_pid, (ewokos_addr_t)call_id, (ewokos_addr_t)ipkg);
    }

    int ipc_reply_try(int to_pid, int ipc_id, proto_t *opkg)
    {
        int res = syscall3(SYS_IPC_GET_RETURN, (ewokos_addr_t)to_pid, (ewokos_addr_t)ipc_id, (ewokos_addr_t)opkg);
        if (res > 0) { //opkg not big enough, must resize it.
            PF->reserve(opkg, res);
            res = syscall3(SYS_IPC_GET_RETURN, (ewokos_addr_t)to_pid, (ewokos_addr_t)ipc_id, (ewokos_addr_t)opkg);
            if (res > 0)
                res = IPC_ERROR_NO_READY;
        }
        if (res == -1)
            return IPC_ERROR_RETRY;
        return res < 0 ? IPC_ERROR_NO_READY : 0;
    }

    uint32_t ipc_poll_pause(ipc_poll_t *poll)
    {
        /* The first few pauses only give the cpu away: a pool worker serves on
         * the caller's own core, so it cannot finish the request in the way
         * while the caller keeps running. After that sleep for real, a little
         * longer each time; a reply cuts the sleep short (the server's
         * SYS_IPC_END wakes its client), a busy server does not. */
        if (poll->tries < IPC_POLL_YIELDS) {
            poll->tries++;
            syscall0(SYS_YIELD);
            return 0;
        }
        uint32_t step = poll->step;
        if (step < IPC_POLL_STEP_MIN_US)
            step = IPC_POLL_STEP_MIN_US;
        usleep(step);
        poll->step = (step * 2 > IPC_POLL_STEP_MAX_US) ? IPC_POLL_STEP_MAX_US : step * 2;
        return step;
    }

    int ipc_call_bounded(int to_pid, int call_id, const proto_t *ipkg, proto_t *opkg, uint32_t budget_usec)
    {
        ipc_poll_t poll = {0, 0};
        uint32_t waited = 0;
        int ipc_id;

        while (true) {
            ipc_id = ipc_call_try(to_pid, call_id, ipkg, opkg != NULL);
            if (ipc_id >= 0)
                break;
            if (ipc_id != IPC_ERROR_RETRY)
                return ipc_id;
            if (waited >= budget_usec)
                return IPC_ERROR_RETRY;
            waited += ipc_poll_pause(&poll);
        }
        if (opkg == NULL)
            return 0;

        PF->clear(opkg);
        poll.tries = 0;
        poll.step = 0;
        while (true) {
            int res = ipc_reply_try(to_pid, ipc_id, opkg);
            if (res != IPC_ERROR_RETRY)
                return res;
            if (waited >= budget_usec)
                return IPC_ERROR_RETRY;
            waited += ipc_poll_pause(&poll);
        }
    }

    inline int ipc_call_wait(int to_pid, int call_id, const proto_t *ipkg)
    {
        proto_t out;
        PF->init(&out);
        int res = ipc_call(to_pid, call_id, ipkg, &out);
        PF->clear(&out);
        return res;
    }

#ifdef __cplusplus
}
#endif
