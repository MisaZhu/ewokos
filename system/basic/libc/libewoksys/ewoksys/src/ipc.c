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
    #define IPC_CALL_SPIN_RETRIES  64

    static inline int ipc_ping(int pid)
    {
        return syscall1(SYS_IPC_PING, (int32_t)pid);
    }

    inline void ipc_ready(void)
    {
        syscall0(SYS_IPC_READY);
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
            break;
        }
        return res;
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
