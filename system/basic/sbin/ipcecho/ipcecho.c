#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/shm.h>
#include <sys/ipc.h>
#include <ewoksys/ipc.h>
#include <ewoksys/ipc_serv.h>
#include <ewoksys/ipc_fast.h>
#include <ewoksys/ipc_idl.h>
#include <ewoksys/cap.h>
#include <ewoksys/proc.h>
#include <ewoksys/klog.h>
#include <ewoksys/kernel_tic.h>

/*
 * ipcecho - pilot server for the seL4-style IPC upgrade.
 *
 * One unified entry (ipc_serv_run_unified via the IDL skeleton) serves:
 *   ECHO_REG        register fastpath echo (words + 1)
 *   ECHO_BUF        legacy proto echo (exercises the single-copy transfer)
 *   ECHO_SHM_SETUP  create a shm segment, mint CAP_SHM, grant it to caller
 *   ECHO_SHM_VERIFY verify a client-written pattern in the segment
 *   ECHO_GRANT      mint CAP_EP on self, grant CAP_X to a requested pid
 *   ECHO_HANG       sleep past the IPC watchdog (abort-path testing)
 *
 * IPC_CAP_CHECK: only CAP_ROOT holders and procs granted CAP_X may call.
 */

#define IPC_SERV_IPCECHO "ipc_serv.ipcecho"

enum {
    ECHO_REG = 1,
    ECHO_BUF = 2,
    ECHO_SHM_SETUP = 3,
    ECHO_SHM_VERIFY = 4,
    ECHO_GRANT = 5,
    ECHO_HANG = 6,
};

#define ECHO_METHODS(X) \
    X(ECHO_REG,        reg, 4, 4) \
    X(ECHO_BUF,        buf, 4096, 4096) \
    X(ECHO_SHM_SETUP,  reg, 4, 4) \
    X(ECHO_SHM_VERIFY, reg, 4, 4) \
    X(ECHO_GRANT,      reg, 4, 4) \
    X(ECHO_HANG,       reg, 4, 4)

/* ---------------- shm state (owned by this server) ---------------- */

static int _shm_id = -1;
static void* _shm_ptr = NULL;
static uint32_t _shm_size = 0;

/* ---------------- method handlers ---------------- */

static int do_echo_reg(int client_pid, const ewokos_addr_t in[4], ewokos_addr_t out[4], void* p) {
    (void)client_pid; (void)p;
    for(int i = 0; i < 4; i++)
        out[i] = in[i] + 1;
    return 0;
}

static int do_echo_buf(int client_pid, proto_t* in, proto_t* out, void* p) {
    (void)client_pid; (void)p;
    int32_t size = 0;
    void* data = proto_read(in, &size);
    if(data != NULL && size > 0)
        PF->add(out, data, (uint32_t)size);
    return 0;
}

static int do_shm_setup(int client_pid, const ewokos_addr_t in[4], ewokos_addr_t out[4], void* p) {
    (void)p;
    uint32_t size = (uint32_t)in[0];
    out[0] = (ewokos_addr_t)-1;
    if(size == 0 || size > (16u << 20))
        return -1;

    if(_shm_id < 0) {
        _shm_id = shmget(IPC_PRIVATE, size, IPC_CREAT | 0666);
        if(_shm_id < 0) {
            out[0] = (ewokos_addr_t)-2; /* shmget failed */
            return -1;
        }
        _shm_ptr = shmat(_shm_id, NULL, 0);
        if(_shm_ptr == NULL || _shm_ptr == (void*)-1) {
            _shm_id = -1;
            out[0] = (ewokos_addr_t)-3; /* shmat failed */
            return -1;
        }
        _shm_size = size;
    }

    /* mint on the live segment (we own it), then delegate the attach right
       to the calling proc; the granted slot is what the client maps */
    int slot = shm_cap_mint(_shm_id, CAP_R | CAP_W | CAP_GRANT);
    if(slot < 0) {
        out[0] = (ewokos_addr_t)-4; /* mint failed */
        return -1;
    }
    int granted = cap_grant(client_pid, slot, CAP_R | CAP_W);
    cap_revoke(slot);
    if(granted < 0) {
        out[0] = (ewokos_addr_t)-5; /* grant failed */
        return -1;
    }

    out[0] = (ewokos_addr_t)_shm_id;
    out[1] = (ewokos_addr_t)_shm_size;
    out[2] = (ewokos_addr_t)granted;
    out[3] = 0;
    return 0;
}

static int do_shm_verify(int client_pid, const ewokos_addr_t in[4], ewokos_addr_t out[4], void* p) {
    (void)client_pid; (void)p;
    int id = (int)in[0];
    uint32_t pattern = (uint32_t)in[1];
    uint32_t words = (uint32_t)in[2];
    out[0] = (ewokos_addr_t)-1;
    out[1] = 0;
    if(id != _shm_id || _shm_ptr == NULL || words > _shm_size / 4)
        return -1;
    const uint32_t* mem = (const uint32_t*)_shm_ptr;
    for(uint32_t i = 0; i < words; i++) {
        if(mem[i] != (pattern | i)) {
            out[1] = i;
            return -1;
        }
    }
    out[0] = 0;
    return 0;
}

static int do_grant(int client_pid, const ewokos_addr_t in[4], ewokos_addr_t out[4], void* p) {
    (void)client_pid; (void)p;
    int target = (int)in[0];
    out[0] = (ewokos_addr_t)-1;
    /* endpoint cap on ourselves, forwarded as execute-only. Resolve the
       owner pid: a pool worker's raw pid is a thread, the CAP_EP check
       matches against the server's main pid */
    int self = proc_getpid(getpid());
    int slot = cap_mint(CAP_EP, CAP_R | CAP_W | CAP_X | CAP_GRANT, self, 0);
    if(slot < 0)
        return -1;
    int granted = cap_grant(target, slot, CAP_X);
    cap_revoke(slot);
    if(granted < 0)
        return -1;
    out[0] = (ewokos_addr_t)granted;
    return 0;
}

static int do_hang(int client_pid, const ewokos_addr_t in[4], ewokos_addr_t out[4], void* p) {
    (void)client_pid; (void)in; (void)p;
    /* RUNNABLE stall past the 10s IPC watchdog: a sleeping handler is a
       legitimate parked stall (60s cap), only a continuous runnable spin
       trips IPC_TIMEOUT_USEC. kernel_tic is a vsyscall read - no sleep.
       kernel_tic's usec out is the FULL kernel microsecond timestamp. */
    uint64_t t0 = 0;
    kernel_tic(NULL, &t0);
    while(true) {
        uint64_t now = 0;
        kernel_tic(NULL, &now);
        if(now - t0 >= 11000000)
            break;
    }
    out[0] = 0xdead;
    return 0;
}

IPC_IDL_DEFINE_SERVER(ipcecho, ECHO_METHODS)

int main(int argc, char** argv) {
    (void)argc; (void)argv;

    if(ipc_serv_reg(IPC_SERV_IPCECHO) != 0) {
        slog("ipcecho: register IPC service failed\n");
        return -1;
    }

    ipcecho_handlers_t handlers;
    memset(&handlers, 0, sizeof(handlers));
    handlers.ECHO_REG = do_echo_reg;
    handlers.ECHO_BUF = do_echo_buf;
    handlers.ECHO_SHM_SETUP = do_shm_setup;
    handlers.ECHO_SHM_VERIFY = do_shm_verify;
    handlers.ECHO_GRANT = do_grant;
    handlers.ECHO_HANG = do_hang;

    if(ipcecho_run(&handlers, NULL, IPC_MULTI_TASK | IPC_CAP_CHECK) != 0) {
        slog("ipcecho: IPC setup refused\n");
        return -1;
    }

    while(1)
        usleep(100000);
    return 0;
}