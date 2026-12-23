/* Same-core raw samples. See porting.qemu/analyze_tailprobe.py. */
#include <ewoksys/ipc_msg.h>
#include <ewoksys/syscall.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/sys.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/wait.h>

#define CHECK(x) do { if(!(x)) { printf("tailprobe: FAIL %d %s\n", __LINE__, #x); return 1; } } while(0)
#define N 1000
#define WARM 12
static const ewokos_addr_t high = ~(ewokos_addr_t)0 - 17;

/* Exercise the old CALL+WAIT ABI against exactly the same server. */
static int queued(ipc_conn_t c, unsigned i, ewokos_addr_t* result) {
    ipc_envelope_t env = {.msg={IPC_MSG_CALL, i, {high, i, 33, 44}}};
    int rc;
    do {
        rc = syscall3(SYS_IPC_MSG, EWOK_MB_CALL, c, (ewokos_addr_t)&env);
    } while(rc == IPC_MSG_AGAIN);
    return rc ? rc : ipc_wait(env.reply, result, 0);
}

#ifndef NO_TRACE
static inline unsigned tick(void) {
    uint64_t v;
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(v) :: "memory");
    return (unsigned)v;
}
#endif

typedef struct {
    unsigned a, b, ns;
} row;
static row samples[2][N + WARM];
static void touch(void) {
    volatile unsigned char* p = (volatile unsigned char*)samples;
    for(unsigned i = 0; i < sizeof(samples); i += 4096) p[i] = 0;
    p[sizeof(samples) - 1] = 0;
}
/* One record per eight samples. Client: start, elapsed ticks, outer ns.
 * Server: arrival, service ticks. Both use unsigned modulo 2^32. */
static void dump(int client) {
    /* Give the serial daemon time to drain its bounded queue. Both passes
     * are complete before the first sleep or print. */
    usleep(20000);
    char buf[512];
    for(int m = 0; m < 2; m++) {
        for(int j = 0; j < N; j += 8) {
            int n = snprintf(buf, sizeof(buf), "tp %c %d %d", client ? 'C' : 'S', m, j);
            for(int k = j; k < j + 8; k++) {
                row r = samples[m][WARM + k];
#ifdef NO_TRACE
                n += snprintf(buf + n, sizeof(buf) - n, " %u", r.ns);
#else
                if(client) n += snprintf(buf + n, sizeof(buf) - n, " %u,%u,%u", r.a, r.b - r.a, r.ns);
                else n += snprintf(buf + n, sizeof(buf) - n, " %u,%u", r.a, r.b - r.a);
#endif
            }
            printf("%s\n", buf);
            if((j / 8) % 4 == 3) usleep(5000);
        }
        usleep(20000);
    }
}

static int client(const char* name) {
    CHECK(!syscall1(SYS_BIND_CORE, 0));
    touch();
    ipc_conn_t c;
    CHECK(!ipc_connect(name, &c));
    static ipc_fast_stats_t a[2], b[2];
    static ipc_sched_stats_t before[2], after[2];
    for(int m = 0; m < 2; m++) {
        CHECK(!ipc_sched_stats(&before[m]));
        CHECK(!ipc_fast_stats(&a[m]));
        for(unsigned i = 0; i < N + WARM; i++) {
            uint64_t ns0, ns1;
            ewokos_addr_t result;
            CHECK(!kernel_tic_nsec(&ns0));
#ifndef NO_TRACE
            unsigned t0 = tick();
#endif
            int rc = m ? ipc_fast_call(c, i, high, i, 33, 44, &result) : queued(c, i, &result);
#ifndef NO_TRACE
            unsigned t1 = tick();
#else
            unsigned t0 = 0, t1 = 0;
#endif
            CHECK(!kernel_tic_nsec(&ns1));
            CHECK(!rc && result == (high ^ i));
            CHECK(ns1 >= ns0 && ns1 - ns0 < UINT32_MAX);
            samples[m][i] = (row){t0, t1, (unsigned)(ns1 - ns0)};
        }
        CHECK(!ipc_fast_stats(&b[m]));
        CHECK(!ipc_sched_stats(&after[m]));
    }
    CHECK(!ipc_disconnect(c));
    usleep(20000);
    for(int m = 0; m < 2; m++) {
        unsigned hits = b[m].direct - a[m].direct;
        unsigned replies = b[m].reg_replies - a[m].reg_replies;
        unsigned returns = after[m].direct_returns - before[m].direct_returns;
        printf("tailprobe: mode=%d n=%u warm=%u hz=%u direct=%u replies=%u returns=%u remote=%u\n",
            m, N, WARM, (unsigned)b[m].frequency, hits, replies, returns,
            (unsigned)(b[m].remote - a[m].remote));
        unsigned expected = m ? N + WARM : 0;
        CHECK(hits == expected && replies == expected && returns == expected);
        CHECK(b[m].frequency && b[m].remote == a[m].remote);
    }
    dump(1);
    return 0;
}

int main(void) {
    setbuf(stdout, NULL);
    CHECK(!syscall1(SYS_BIND_CORE, 0));
    char name[IPC_NAME_MAX];
    snprintf(name, sizeof(name), "tp.%d", getpid());
    ipc_endpoint_t ep;
    CHECK(!ipc_endpoint_create(4, &ep) && !ipc_publish(ep, name));
    int pid = fork();
    CHECK(pid >= 0);
    if(!pid) exit(client(name));
    touch();
    for(int m = 0; m < 2; m++) {
        ipc_envelope_t env;
        CHECK(!ipc_receive(ep, &env));
        for(unsigned i = 0; i < N + WARM; i++) {
#ifndef NO_TRACE
            row* r = &samples[m][i];
            r->a = tick();
#endif
            CHECK(env.msg.type == IPC_MSG_CALL && env.sender_pid == pid && env.sender_uuid);
            CHECK(env.msg.opcode == i && env.msg.args[0] == high && env.msg.args[1] == i);
            CHECK(env.msg.args[2] == 33 && env.msg.args[3] == 44);
#ifndef NO_TRACE
            r->b = tick();
#endif
            if(i + 1 == N + WARM) CHECK(!ipc_reply_scalar(env.reply, high ^ i));
            else CHECK(!ipc_reply_receive(ep, env.reply, high ^ i, &env));
        }
    }
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && WEXITSTATUS(status) == 0);
    CHECK(!ipc_endpoint_close(ep));
#ifndef NO_TRACE
    dump(0);
#endif
    printf("tailprobe: PASS\n");
    usleep(20000);
    return 0;
}
