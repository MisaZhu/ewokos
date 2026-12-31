#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <ewoksys/ipc.h>
#include <ewoksys/ipc_serv.h>
#include <ewoksys/ipc_fast.h>
#include <ewoksys/ipc_idl.h>
#include <ewoksys/cap.h>
#include <ewoksys/proc.h>
#include <ewoksys/session.h>
#include <ewoksys/kernel_tic.h>

/*
 * ipcbench - pilot client for the seL4-style IPC upgrade. Run as root.
 *
 * Exercises: register fastpath vs legacy latency, 4MB single-copy echo
 * (direct reply + staging fallback), the folded fast_buf rendezvous vs an
 * IPC_NO_FAST_BUF legacy baseline, CAP_EP grant to a de-rooted child,
 * CAP_SHM mint/grant/map zero-copy bulk, userspace async callback, and
 * watchdog abort of a hung fast/legacy call. Exits 0 only if all pass.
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

/* IDL-generated typed client wrapper for the register method */
#define ECHO_REG_METHODS(X) X(ECHO_REG, reg, 4, 4)
IPC_IDL_DEFINE_CLIENT(ECHO_REG_METHODS)

#define LATENCY_N   10000
#define BUF_SIZE    (4u << 20)
#define SHM_SIZE    (4u << 20)
#define SHM_PATTERN 0xA5A50000u

static int _fail = 0;

static void check(int ok, const char* name) {
    printf("  [%s] %s\n", ok ? " ok " : "FAIL", name);
    if(!ok)
        _fail = 1;
}

static uint64_t now_usec(void) {
    /* coarse kernel_tic only advances on timer ticks - too granular for
       short benchmarks; prefer the interpolated fine clock */
    uint64_t nsec = 0;
    if(kernel_tic_nsec(&nsec) == 0)
        return nsec / 1000;
    uint64_t usec = 0;
    kernel_tic(NULL, &usec);
    return usec;
}

/* true legacy proto round trip with the 4 words packed as a 32-byte payload
   (the same shape the non-aarch64 fast fallback uses). IPC_NO_FAST_BUF keeps
   it on the CALL+GET_RETURN pair - without the opt-out libc would fold the
   wait and this would no longer be a legacy baseline. */
static int legacy_call(int pid, int call_id, const ewokos_addr_t in[4], ewokos_addr_t out[4]) {
    ewokos_addr_t zero[4] = {0, 0, 0, 0};
    if(in == NULL)
        in = zero;
    proto_t ipkg, opkg;
    PF->init(&ipkg)->add(&ipkg, in, 32);
    PF->init(&opkg);
    int res = ipc_call(pid, call_id | IPC_NO_FAST_BUF, &ipkg, &opkg);
    if(res == 0 && out != NULL) {
        if(proto_read_to(&opkg, out, 32) != 32)
            res = -1;
    }
    PF->clear(&ipkg);
    PF->clear(&opkg);
    return res;
}

static int serv_pid = -1;

/* ---------------- latency: fast vs legacy ---------------- */

static void bench_latency(void) {
    ewokos_addr_t in[4] = {0, 0, 0, 0};
    ewokos_addr_t out[4];
    int ok = 1;

    uint64_t t0 = now_usec();
    for(int i = 0; i < LATENCY_N; i++) {
        in[0] = (ewokos_addr_t)i;
        if(ECHO_REG_call(serv_pid, in, out) != 0 || out[0] != (ewokos_addr_t)(i + 1)) {
            ok = 0;
            break;
        }
    }
    uint64_t fast_us = now_usec() - t0;
    check(ok, "fast ECHO_REG x10000 correct");

    ok = 1;
    t0 = now_usec();
    for(int i = 0; i < LATENCY_N; i++) {
        in[0] = (ewokos_addr_t)i;
        if(legacy_call(serv_pid, ECHO_REG, in, out) != 0 || out[0] != (ewokos_addr_t)(i + 1)) {
            ok = 0;
            break;
        }
    }
    uint64_t legacy_us = now_usec() - t0;
    check(ok, "legacy ECHO_REG x10000 correct");

    printf("  latency: fast %llu usec/call, legacy %llu usec/call (N=%d)\n",
            (unsigned long long)(fast_us / LATENCY_N),
            (unsigned long long)(legacy_us / LATENCY_N), LATENCY_N);
    check(fast_us < legacy_us, "fast path beats legacy");
}

/* ---------------- 4MB echo: direct reply + staging fallback ---------------- */

static void bench_buf(void) {
    uint8_t* bin = (uint8_t*)malloc(BUF_SIZE);
    uint8_t* bout = (uint8_t*)malloc(BUF_SIZE);
    if(bin == NULL || bout == NULL) {
        check(0, "4MB buffers allocated");
        free(bin);
        free(bout);
        return;
    }
    for(uint32_t i = 0; i < BUF_SIZE; i++)
        bin[i] = (uint8_t)(i * 7 + 3);

    proto_t in, out;
    PF->init(&in)->add(&in, bin, BUF_SIZE);

    /* pre-reserved reply buffer: the kernel copies server-user -> client-user
       directly (captured-buffer reply, no staging) */
    PF->init(&out);
    PF->reserve(&out, BUF_SIZE);
    uint64_t t0 = now_usec();
    int res = ipc_call(serv_pid, ECHO_BUF, &in, &out);
    uint64_t direct_us = now_usec() - t0;
    int ok = (res == 0 && proto_read_to(&out, bout, BUF_SIZE) == (int32_t)BUF_SIZE &&
            memcmp(bin, bout, BUF_SIZE) == 0);
    check(ok, "4MB ECHO_BUF direct reply");
    printf("  4MB direct: %llu usec (%llu MB/s)\n",
            (unsigned long long)direct_us,
            (unsigned long long)(direct_us ? BUF_SIZE / direct_us : 0));
    PF->clear(&out);

    /* small reply buffer: too-small resize dance keeps working through the
       staging fallback */
    PF->init(&out);
    t0 = now_usec();
    res = ipc_call(serv_pid, ECHO_BUF, &in, &out);
    uint64_t staged_us = now_usec() - t0;
    ok = (res == 0 && proto_read_to(&out, bout, BUF_SIZE) == (int32_t)BUF_SIZE &&
            memcmp(bin, bout, BUF_SIZE) == 0);
    check(ok, "4MB ECHO_BUF staging fallback (resize)");
    printf("  4MB staged: %llu usec (%llu MB/s)\n",
            (unsigned long long)staged_us,
            (unsigned long long)(staged_us ? BUF_SIZE / staged_us : 0));

    PF->clear(&in);
    PF->clear(&out);
    free(bin);
    free(bout);
}

/* ---------------- folded fast_buf vs IPC_NO_FAST_BUF baseline ---------------- */

#define FBUF_N     20000
#define FBUF_SMALL 64

static void bench_fastbuf(void) {
    uint8_t bin[FBUF_SMALL], bout[FBUF_SMALL];
    for(uint32_t i = 0; i < FBUF_SMALL; i++)
        bin[i] = (uint8_t)(i * 3 + 1);
    proto_t in, out;
    PF->init(&in)->add(&in, bin, FBUF_SMALL);

    /* folded: ipc_call rides IPC_FAST_BUF - one syscall, reply single-copied
       straight into opkg while the caller blocks inside CALL */
    int ok = 1;
    PF->init(&out);
    uint64_t t0 = now_usec();
    for(int i = 0; i < FBUF_N; i++) {
        if(ipc_call(serv_pid, ECHO_BUF, &in, &out) != 0 ||
                proto_read_to(&out, bout, FBUF_SMALL) != FBUF_SMALL ||
                memcmp(bin, bout, FBUF_SMALL) != 0) {
            ok = 0;
            break;
        }
    }
    uint64_t folded_us = now_usec() - t0;
    check(ok, "folded fast_buf small echo correct");

    /* baseline: IPC_NO_FAST_BUF forces the legacy CALL+GET_RETURN pair */
    ok = 1;
    PF->clear(&out);
    t0 = now_usec();
    for(int i = 0; i < FBUF_N; i++) {
        if(ipc_call(serv_pid, ECHO_BUF | IPC_NO_FAST_BUF, &in, &out) != 0 ||
                proto_read_to(&out, bout, FBUF_SMALL) != FBUF_SMALL ||
                memcmp(bin, bout, FBUF_SMALL) != 0) {
            ok = 0;
            break;
        }
    }
    uint64_t legacy_us = now_usec() - t0;
    check(ok, "IPC_NO_FAST_BUF baseline echo correct");

    printf("  fast_buf latency: folded %llu usec/call, legacy %llu usec/call (N=%d)\n",
            (unsigned long long)(folded_us / FBUF_N),
            (unsigned long long)(legacy_us / FBUF_N), FBUF_N);
    check(folded_us <= legacy_us, "folded fast_buf <= legacy baseline");
    PF->clear(&out);

    /* the opt-out baseline still serves a large staged reply (4MB) */
    uint8_t* big = (uint8_t*)malloc(BUF_SIZE);
    uint8_t* bigout = (uint8_t*)malloc(BUF_SIZE);
    if(big != NULL && bigout != NULL) {
        for(uint32_t i = 0; i < BUF_SIZE; i++)
            big[i] = (uint8_t)(i * 5 + 2);
        proto_t bin4, bout4;
        PF->init(&bin4)->add(&bin4, big, BUF_SIZE);
        PF->init(&bout4);
        int res = ipc_call(serv_pid, ECHO_BUF | IPC_NO_FAST_BUF, &bin4, &bout4);
        ok = (res == 0 && proto_read_to(&bout4, bigout, BUF_SIZE) == (int32_t)BUF_SIZE &&
                memcmp(big, bigout, BUF_SIZE) == 0);
        check(ok, "4MB ECHO_BUF via IPC_NO_FAST_BUF baseline");
        PF->clear(&bin4);
        PF->clear(&bout4);
    }
    else {
        check(0, "4MB baseline buffers allocated");
    }
    free(big);
    free(bigout);
    PF->clear(&in);
}

/* ---------------- de-rooted children: cap grant + shm ---------------- */

/* child A: setuid(100) revokes inherited caps; waits for the parent to get
   it granted CAP_X, then exercises the cap-checked endpoint + shm cap */
static void child_granted(int ready_fd, int go_fd) {
    int fail = 0;
    setuid(100);
    if(write(ready_fd, "R", 1) != 1)
        _exit(1);
    char c = 0;
    if(read(go_fd, &c, 1) != 1)
        _exit(1);

    ewokos_addr_t in[4] = {41, 0, 0, 0};
    ewokos_addr_t out[4] = {0, 0, 0, 0};
    int res = ipc_fast_call(serv_pid, ECHO_REG, in, out);
    if(res != 0 || out[0] != 42) {
        printf("  [FAIL] granted child fast call (res=%d)\n", res);
        fail = 1;
    }
    else
        printf("  [ ok ] granted child fast call\n");

    /* shm cap: setup -> map -> write pattern -> server verifies */
    in[0] = SHM_SIZE;
    res = ipc_fast_call(serv_pid, ECHO_SHM_SETUP, in, out);
    if(res != 0 || (int)out[0] < 0) {
        printf("  [FAIL] ECHO_SHM_SETUP (res=%d code=%d)\n", res, (int)out[0]);
        _exit(1);
    }
    int shm_id = (int)out[0];
    int slot = (int)out[2];
    uint32_t* mem = (uint32_t*)shm_cap_map(slot);
    if(mem == NULL) {
        printf("  [FAIL] shm_cap_map(slot=%d)\n", slot);
        _exit(1);
    }
    printf("  [ ok ] shm_cap_map granted segment\n");

    uint32_t words = SHM_SIZE / 4;
    uint64_t t0 = now_usec();
    for(uint32_t i = 0; i < words; i++)
        mem[i] = SHM_PATTERN | i;
    uint64_t write_us = now_usec() - t0;

    in[0] = (ewokos_addr_t)shm_id;
    in[1] = SHM_PATTERN;
    in[2] = words;
    res = ipc_fast_call(serv_pid, ECHO_SHM_VERIFY, in, out);
    uint64_t total_us = now_usec() - t0;
    if(res != 0 || out[0] != 0) {
        printf("  [FAIL] ECHO_SHM_VERIFY (res=%d bad=%llu)\n", res, (unsigned long long)out[1]);
        fail = 1;
    }
    else
        printf("  [ ok ] shm zero-copy bulk verified (write %llu usec, write+verify %llu usec, %llu MB/s)\n",
                (unsigned long long)write_us, (unsigned long long)total_us,
                (unsigned long long)(write_us ? SHM_SIZE / write_us : 0));

    /* capability-addressed legacy call through the granted CAP_EP slot */
    int ep_slot = -1;
    cap_info_t info;
    for(int i = 0; i < CNODE_SLOTS; i++) {
        if(cap_get(i, &info) == 0 && info.cap.type == CAP_EP) {
            ep_slot = i;
            break;
        }
    }
    if(ep_slot < 0) {
        printf("  [FAIL] granted CAP_EP not found\n");
        fail = 1;
    }
    else {
        proto_t ipkg, opkg;
        PF->init(&ipkg)->add(&ipkg, in, 32);
        PF->init(&opkg);
        in[0] = 7;
        PF->clear(&ipkg)->add(&ipkg, in, 32);
        res = ipc_call_cap(ep_slot, ECHO_REG, &ipkg, &opkg);
        ewokos_addr_t r[4] = {0, 0, 0, 0};
        if(res != 0 || proto_read_to(&opkg, r, 32) != 32 || r[0] != 8) {
            printf("  [FAIL] ipc_call_cap (res=%d)\n", res);
            fail = 1;
        }
        else
            printf("  [ ok ] ipc_call_cap via granted CAP_EP\n");
        PF->clear(&ipkg);
        PF->clear(&opkg);
    }

    /* a slot with no CAP_SHM never maps */
    if(shm_cap_map(-1) != NULL) {
        printf("  [FAIL] shm_cap_map(-1) refused\n");
        fail = 1;
    }
    _exit(fail);
}

/* child B: never granted - every call must be refused */
static void child_ungranted(void) {
    setuid(100);
    ewokos_addr_t in[4] = {1, 2, 3, 4};
    ewokos_addr_t out[4] = {0, 0, 0, 0};
    int res = ipc_fast_call(serv_pid, ECHO_REG, in, out);
    int ok = (res < 0);
    printf("  [%s] ungranted child fast call refused (res=%d)\n", ok ? " ok " : "FAIL", res);
    res = legacy_call(serv_pid, ECHO_REG, in, out);
    ok = (res != 0);
    printf("  [%s] ungranted child legacy call refused (res=%d)\n", ok ? " ok " : "FAIL", res);
    _exit(ok ? 0 : 1);
}

static void bench_caps(void) {
    int status = 0;

    /* negative first: no grant exists yet */
    int32_t pid = fork();
    if(pid == 0)
        child_ungranted();
    wait(&status);
    check(pid > 0 && status == 0, "ungranted child checks passed");

    /* granted child: synchronize setuid -> grant -> go over pipes */
    int ready_pipe[2], go_pipe[2];
    if(pipe(ready_pipe) != 0 || pipe(go_pipe) != 0) {
        check(0, "sync pipes");
        return;
    }
    pid = fork();
    if(pid == 0) {
        close(ready_pipe[0]);
        close(go_pipe[1]);
        child_granted(ready_pipe[1], go_pipe[0]);
    }
    close(ready_pipe[1]);
    close(go_pipe[0]);

    char c = 0;
    int ok = (read(ready_pipe[0], &c, 1) == 1); /* child is uid 100 now */
    ewokos_addr_t in[4] = {(ewokos_addr_t)pid, 0, 0, 0};
    ewokos_addr_t out[4] = {0, 0, 0, 0};
    int res = ipc_fast_call(serv_pid, ECHO_GRANT, in, out);
    ok = ok && (res == 0 && (int)out[0] >= 0);
    check(ok, "ECHO_GRANT for de-rooted child");
    if(write(go_pipe[1], "G", 1) != 1)
        check(0, "go signal");
    close(ready_pipe[0]);
    close(go_pipe[1]);
    wait(&status);
    check(status == 0, "granted child checks passed");
}

/* ---------------- userspace async callback ---------------- */

static volatile int _async_done = 0;
static int _async_status = -1;
static ewokos_addr_t _async_out[4];

static void async_cb(int status, const ewokos_addr_t out[4], void* arg) {
    (void)arg;
    _async_status = status;
    memcpy(_async_out, out, sizeof(_async_out));
    _async_done = 1;
}

static void bench_async(void) {
    ewokos_addr_t in[4] = {7, 8, 9, 10};
    int tid = ipc_fast_call_async(serv_pid, ECHO_REG, in, async_cb, NULL);
    check(tid >= 0, "ipc_fast_call_async started");
    for(int i = 0; i < 5000 && !_async_done; i++)
        usleep(1000);
    check(_async_done && _async_status == 0 && _async_out[0] == 8,
            "async callback delivered reply words");
    if(!_async_done || _async_status != 0 || _async_out[0] != 8)
        printf("  async diag: done=%d status=%d out0=%llu\n", _async_done,
                _async_status, (unsigned long long)_async_out[0]);
}

/* ---------------- watchdog abort of a hung server ---------------- */

static void bench_hang(void) {
    ewokos_addr_t out[4] = {0, 0, 0, 0};
    uint64_t t0 = now_usec();
    int res = ipc_fast_call(serv_pid, ECHO_HANG, NULL, out);
    uint64_t us = now_usec() - t0;
    check(res < 0 && us < 15000000, "hung fast call aborted with error");
    printf("  fast hang: res=%d after %llu usec\n", res, (unsigned long long)us);

    t0 = now_usec();
    res = legacy_call(serv_pid, ECHO_HANG, NULL, out);
    us = now_usec() - t0;
    check(res != 0 && us < 15000000, "hung legacy call aborted as before");
    printf("  legacy hang: res=%d after %llu usec\n", res, (unsigned long long)us);

    /* the server must still serve after the aborts */
    ewokos_addr_t in[4] = {5, 0, 0, 0};
    res = ipc_fast_call(serv_pid, ECHO_REG, in, out);
    check(res == 0 && out[0] == 6, "server healthy after watchdog aborts");
}

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    printf("ipcbench: start\n");

    serv_pid = ipc_serv_get(IPC_SERV_IPCECHO);
    if(serv_pid < 0) {
        /* proc_exec REPLACES the caller: spawn via fork + detach + exec
           (the bgrun idiom), then wait for the service registration */
        int32_t pid = fork();
        if(pid == 0) {
            proc_detach();
            if(proc_exec("/sbin/ipcecho") != 0)
                _exit(1);
            _exit(0);
        }
        if(pid < 0) {
            printf("ipcbench: cannot fork for ipcecho\n");
            return 1;
        }
        for(int i = 0; i < 500 && serv_pid < 0; i++) {
            usleep(10000);
            serv_pid = ipc_serv_get(IPC_SERV_IPCECHO);
        }
        if(serv_pid < 0) {
            printf("ipcbench: cannot spawn ipcecho\n");
            return 1;
        }
    }
    if(ipc_wait_ready(serv_pid) != 0) {
        printf("ipcbench: ipcecho never became ready\n");
        return 1;
    }
    printf("ipcbench: ipcecho pid=%d\n", serv_pid);

    bench_latency();
    bench_buf();
    bench_fastbuf();
    bench_caps();
    bench_async();
    bench_hang();

    /* real-service migration: sessiond reload over the fast path */
    check(session_reload() == 0, "session_reload via sessiond fast path");

    printf("ipcbench: %s\n", _fail ? "FAILED" : "ALL PASSED");
    return _fail;
}