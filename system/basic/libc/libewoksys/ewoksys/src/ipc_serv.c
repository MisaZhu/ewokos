#include <ewoksys/ipc.h>
#include <ewoksys/ipc_serv.h>
#include <ewoksys/ipc_fast.h>
#include <ewoksys/syscall.h>
#include <ewoksys/thread.h>
#include <ewoksys/core.h>

#ifdef __cplusplus
extern "C"
{
#endif

    static int ipc_setup(ipc_handle_t handle, void *p, int flags)
    {
        return syscall3(SYS_IPC_SETUP, (ewokos_addr_t)handle, (ewokos_addr_t)p, (ewokos_addr_t)flags);
    }

    static int ipc_set_return(uint32_t ipc_id, const proto_t *pkg)
    {
        syscall2(SYS_IPC_SET_RETURN, (ewokos_addr_t)ipc_id, (ewokos_addr_t)pkg);
        return 0;
    }

    static void ipc_end(void)
    {
        syscall0(SYS_IPC_END);
    }

    static int32_t ipc_get_info(uint32_t ipc_id, int32_t *pid, int32_t *call_id, proto_t *arg)
    {
        int32_t ipc_info[2];
        int32_t res = syscall3(SYS_IPC_GET_ARG, (ewokos_addr_t)ipc_id, (ewokos_addr_t)ipc_info, (ewokos_addr_t)arg);
        *pid = ipc_info[0];
        *call_id = ipc_info[1];
        return res;
    }

    int ipc_serv_reg(const char *ipc_serv_id)
    {
        int core_pid = syscall0(SYS_CORE_PID);
        if (core_pid < 0)
            return -1;

        int res = -1;
        proto_t in, out;
        PF->init(&out);

        PF->init(&in)->adds(&in, ipc_serv_id);
        if (ipc_call(core_pid, CORE_CMD_IPC_SERV_REG, &in, &out) == 0)
        {
            res = proto_read_int(&out);
        }

        PF->clear(&in);
        PF->clear(&out);
        return res;
    }

    int ipc_serv_get(const char *ipc_serv_id)
    {
        int core_pid = syscall0(SYS_CORE_PID);
        if (core_pid < 0)
            return -1;

        int res = -1;
        proto_t in, out;
        PF->init(&out);

        PF->init(&in)->adds(&in, ipc_serv_id);
        if (ipc_call(core_pid, CORE_CMD_IPC_SERV_GET, &in, &out) == 0)
        {
            res = proto_read_int(&out);
        }

        PF->clear(&in);
        PF->clear(&out);
        return res;
    }

    int ipc_serv_unreg(const char *ipc_serv_id)
    {
        int core_pid = syscall0(SYS_CORE_PID);
        if (core_pid < 0)
            return -1;

        int res = -1;
        proto_t in, out;
        PF->init(&out);

        PF->init(&in)->adds(&in, ipc_serv_id);
        if (ipc_call(core_pid, CORE_CMD_IPC_SERV_UNREG, &in, &out) == 0)
        {
            res = proto_read_int(&out);
        }

        PF->clear(&in);
        PF->clear(&out);
        return res;
    }

    static ipc_serv_handle_t _ipc_serv_handle;
    static ipc_handled_t _ipc_handled;
    static ipc_fast_handle_t _ipc_fast_handle;

    static void handle_ipc(uint32_t ipc_id, void *p)
    {
        /*
         * Kernel ipc workers (IPC_MULTI_TASK / IPC_MULTI_CORE) are spawned
         * straight into this handler and never pass through thread_entry(), so
         * cache the thread id in the worker's TLS block on its first request.
         * Guarded by __ewok_tls_get_tid() (a TPIDR_EL0 read that never traps or
         * mallocs), it is free once cached and keeps the heap lock's
         * pthread_self() off the syscall path for the pool workers that malloc
         * the most (netd, vfsd). In single-task mode this runs on the main
         * context, whose id _start() already cached, so the guard skips it.
         */
        if(__ewok_tls_get_tid() < 0)
            __ewok_tls_init_tid((int32_t)syscall0(SYS_GET_THREAD_ID));

        int32_t pid, cmd;
        proto_t in;
        PF->init(&in);

        int res = ipc_get_info(ipc_id, &pid, &cmd, &in);
        if(res < 0) {
            ipc_end();
            return;
        }

        if(res > 0) { //in not big enough, have to resize it
            PF->reserve(&in, res);
            if(ipc_get_info(ipc_id, &pid, &cmd, &in) != 0) {
                ipc_end();
                return;
            }
        }

        proto_t out;
        PF->init(&out);
        /* strip the ABI flags: a fast-class method can also arrive through
           the legacy proto path (non-aarch64 fallback), and a buffered-fast
           (IPC_FAST_BUF) call rides this same legacy handler */
        _ipc_serv_handle(pid, (cmd & IPC_NON_RETURN_MASK & ~IPC_FAST & ~IPC_FAST_BUF), &in, &out, p);

        PF->clear(&in);

        if ((cmd & IPC_NON_RETURN) == 0)
        { // need return
            ipc_set_return(ipc_id, &out);
        }
        PF->clear(&out);

        if (_ipc_handled != NULL)
            _ipc_handled(p);
        ipc_end();
    }

    int ipc_serv_run(ipc_serv_handle_t handle, ipc_handled_t handled, void *p, int flags)
    {
        _ipc_serv_handle = handle;
        _ipc_handled = handled;

        int ret = ipc_setup(handle_ipc, p, flags);
        if (ret == 0)
            ipc_ready();
        return ret;
    }

    /*
     * Fast entry: the kernel injects (uid, p, w0..w3, call_id, client_pid)
     * into x0..x7, so this 8-arg C function IS the registered handler. The
     * fast handler answers via ipc_fast_reply + ipc_serv_fast_end itself.
     */
    static void handle_ipc_fast(uint32_t uid, void *p,
            ewokos_addr_t w0, ewokos_addr_t w1, ewokos_addr_t w2, ewokos_addr_t w3,
            int32_t call_id, int32_t client_pid)
    {
        /* pool workers never pass through thread_entry(): cache the tid the
           same way handle_ipc does (free once cached) */
        if(__ewok_tls_get_tid() < 0)
            __ewok_tls_init_tid((int32_t)syscall0(SYS_GET_THREAD_ID));

        if(_ipc_fast_handle != NULL)
            _ipc_fast_handle(uid, p, w0, w1, w2, w3, call_id, client_pid);
        else
            ipc_serv_fast_end(); /* nobody answers: END aborts the task */

        if(_ipc_handled != NULL)
            _ipc_handled(p);
    }

    int ipc_serv_run_fast(ipc_fast_handle_t handle, ipc_handled_t handled, void *p, int flags)
    {
        _ipc_fast_handle = handle;
        _ipc_handled = handled;

        int ret = ipc_setup((ipc_handle_t)handle_ipc_fast, p, flags);
        if(ret == 0)
            ipc_ready();
        return ret;
    }

    /*
     * Unified entry: one 8-arg handler serves both ABIs. Fast tasks carry
     * IPC_FAST in the injected call_id; legacy tasks see the extra register
     * args zeroed and only use (uid, p).
     */
    static void handle_ipc_unified(uint32_t uid, void *p,
            ewokos_addr_t w0, ewokos_addr_t w1, ewokos_addr_t w2, ewokos_addr_t w3,
            int32_t call_id, int32_t client_pid)
    {
        if((call_id & IPC_FAST) != 0) {
            handle_ipc_fast(uid, p, w0, w1, w2, w3, call_id, client_pid);
            return;
        }
        handle_ipc(uid, p);
    }

    int ipc_serv_run_unified(ipc_fast_handle_t fast_handle,
            ipc_serv_handle_t legacy_handle,
            ipc_handled_t handled, void *p, int flags)
    {
        _ipc_fast_handle = fast_handle;
        _ipc_serv_handle = legacy_handle;
        _ipc_handled = handled;

        int ret = ipc_setup((ipc_handle_t)handle_ipc_unified, p, flags);
        if(ret == 0)
            ipc_ready();
        return ret;
    }

    void ipc_serv_fast_end(void)
    {
        ipc_end();
    }

#ifdef __cplusplus
}
#endif
