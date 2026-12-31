#include <ewoksys/ipc_fast.h>
#include <ewoksys/ipc.h>
#include <ewoksys/syscall.h>
#include <ewoksys/thread.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* Same contention policy as ipc_call: a spin window for short RPCs,
     * then unbounded sleeping backoff (early boot has long busy windows). */
    #define IPC_FAST_SPIN_RETRIES  8192

#ifdef __aarch64__

    int ipc_fast_call(int pid, int call_id, const ewokos_addr_t in[4], ewokos_addr_t out[4])
    {
        if (pid < 0)
            return IPC_ERROR_NO_READY;
        ewokos_addr_t w[4] = {0, 0, 0, 0};
        if (in != NULL)
            memcpy(w, in, sizeof(w));
        if (out == NULL)
            out = w; /* the trap always stores 4 reply words */

        uint32_t backoff = 500;
        uint32_t retries = 0;
        while (true) {
            /* words ride in arg3..6 (x4..x7); arg2 carries the out pointer
               for the asm stub (the kernel ignores it on a fast call) */
            int res = (int)syscall7(SYS_IPC_CALL, pid, call_id | IPC_FAST, out,
                    w[0], w[1], w[2], w[3]);
            if (res == 0)
                return 0;
            if (res != IPC_ERROR_RETRY)
                return res;
            if (++retries > IPC_FAST_SPIN_RETRIES) {
                usleep(backoff);
                if (backoff < 20000)
                    backoff *= 2;
            }
        }
    }

    int ipc_fast_call_nb(int pid, int call_id, const ewokos_addr_t in[4])
    {
        if (pid < 0)
            return IPC_ERROR_NO_READY;
        ewokos_addr_t w[4] = {0, 0, 0, 0};
        if (in != NULL)
            memcpy(w, in, sizeof(w));

        uint32_t backoff = 500;
        uint32_t retries = 0;
        while (true) {
            int res = (int)syscall7(SYS_IPC_CALL, pid, call_id | IPC_FAST | IPC_NON_RETURN, 0,
                    w[0], w[1], w[2], w[3]);
            if (res == 0)
                return 0;
            if (res != IPC_ERROR_RETRY)
                return res;
            if (++retries > IPC_FAST_SPIN_RETRIES) {
                usleep(backoff);
                if (backoff < 20000)
                    backoff *= 2;
            }
        }
    }

    void ipc_fast_reply(uint32_t uid, ewokos_addr_t r0, ewokos_addr_t r1, ewokos_addr_t r2, ewokos_addr_t r3)
    {
        /* uid in arg0 (gpr[1]), the 4 words in arg1..4 (gpr[2..5]) */
        syscall5(SYS_IPC_END, uid, r0, r1, r2, r3);
    }

#else /* !__aarch64__: legacy proto fallback, same API */

    int ipc_fast_call(int pid, int call_id, const ewokos_addr_t in[4], ewokos_addr_t out[4])
    {
        ewokos_addr_t w[4] = {0, 0, 0, 0};
        if (in != NULL)
            memcpy(w, in, sizeof(w));
        proto_t in_pkg, out_pkg;
        PF->init(&in_pkg)->add(&in_pkg, w, sizeof(w));
        PF->init(&out_pkg);
        /* strip the fast-class bits: the unified server's legacy handler
           serves the same method from the packed payload (the kernel fast
           paths read gpr[4..7], which only aarch64 wide trap stubs fill) */
        int res = ipc_call(pid, call_id & ~(IPC_FAST | IPC_FAST_BUF), &in_pkg, &out_pkg);
        if (res == 0 && out != NULL) {
            if (proto_read_to(&out_pkg, out, sizeof(w)) != (int32_t)sizeof(w))
                res = -1;
        }
        PF->clear(&in_pkg);
        PF->clear(&out_pkg);
        return res;
    }

    int ipc_fast_call_nb(int pid, int call_id, const ewokos_addr_t in[4])
    {
        ewokos_addr_t w[4] = {0, 0, 0, 0};
        if (in != NULL)
            memcpy(w, in, sizeof(w));
        proto_t in_pkg;
        PF->init(&in_pkg)->add(&in_pkg, w, sizeof(w));
        int res = ipc_call_wait(pid, call_id & ~(IPC_FAST | IPC_FAST_BUF), &in_pkg);
        PF->clear(&in_pkg);
        return res;
    }

    void ipc_fast_reply(uint32_t uid, ewokos_addr_t r0, ewokos_addr_t r1, ewokos_addr_t r2, ewokos_addr_t r3)
    {
        /* fast tasks never reach a non-aarch64 server (clients fall back to
           the legacy proto path, answered via SET_RETURN) */
        (void)uid; (void)r0; (void)r1; (void)r2; (void)r3;
    }

#endif /* __aarch64__ */

    typedef struct {
        int pid;
        int call_id;
        ewokos_addr_t in[4];
        ipc_fast_cb_t cb;
        void* arg;
    } ipc_fast_async_t;

    static void* ipc_fast_async_entry(void* p)
    {
        ipc_fast_async_t* a = (ipc_fast_async_t*)p;
        ewokos_addr_t out[4] = {0, 0, 0, 0};
        int status = ipc_fast_call(a->pid, a->call_id, a->in, out);
        ipc_fast_cb_t cb = a->cb;
        void* arg = a->arg;
        free(a);
        cb(status, out, arg);
        return NULL;
    }

    int ipc_fast_call_async(int pid, int call_id, const ewokos_addr_t in[4], ipc_fast_cb_t cb, void* arg)
    {
        if (cb == NULL)
            return -1;
        ipc_fast_async_t* a = (ipc_fast_async_t*)malloc(sizeof(ipc_fast_async_t));
        if (a == NULL)
            return -1;
        a->pid = pid;
        a->call_id = call_id;
        memset(a->in, 0, sizeof(a->in));
        if (in != NULL)
            memcpy(a->in, in, sizeof(a->in));
        a->cb = cb;
        a->arg = arg;
        int tid = thread_create(ipc_fast_async_entry, a);
        if (tid < 0)
            free(a);
        return tid;
    }

#ifdef __cplusplus
}
#endif