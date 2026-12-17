#include <ewoksys/ipc_msg.h>
#include <ewoksys/syscall.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/sys.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>

#define CHECK(x) do { if(!(x)) { printf("fastbench: FAIL %d %s\n", __LINE__, #x); return 1; } } while(0)
#define N 100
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

static int client(const char* name, int core) {
    CHECK((int)syscall1(SYS_BIND_CORE, core) == core);
    ipc_conn_t c;
    CHECK(!ipc_connect(name, &c));
    for(int fast=0; fast<2; fast++) {
        unsigned sample[N];
        ipc_fast_stats_t a, b;
        CHECK(!ipc_fast_stats(&a));
        for(int j=-WARM; j<N; j++) {
            unsigned i = j + WARM;
            uint64_t start, end;
            ewokos_addr_t result;
            CHECK(!kernel_tic_nsec(&start));
            int rc = fast ? ipc_fast_call(c, i, high, i, 33, 44, &result) : queued(c, i, &result);
            CHECK(!kernel_tic_nsec(&end) && end >= start);
            CHECK(!rc && result == (high ^ i));
            if(j < 0) continue;
            int pos = j;
            while(pos && sample[pos-1] > end-start) {
                sample[pos] = sample[pos-1];
                pos--;
            }
            sample[pos] = end-start;
        }
        CHECK(!ipc_fast_stats(&b));
        unsigned hits = b.direct - a.direct;
        printf("fastbench: %s %s n=100 p50_ns=%u p95_ns=%u p99_ns=%u direct=%u replies=%u remote=%u\n",
               core ? "cross" : "same", fast ? "auto" : "queued",
               sample[49], sample[94], sample[98], hits,
               (unsigned)(b.reg_replies-a.reg_replies), (unsigned)(b.remote-a.remote));
#ifdef __aarch64__
        if(fast && !core) {
            CHECK(hits && b.reg_replies > a.reg_replies && b.frequency);
            printf("fastbench: match_ticks=%u service_ticks=%u reply_ticks=%u hz=%u\n",
                   (unsigned)(b.match_ticks-a.match_ticks), (unsigned)(b.service_ticks-a.service_ticks),
                   (unsigned)(b.reply_ticks-a.reply_ticks), (unsigned)b.frequency);
        }
        if(fast && core) CHECK(!hits && b.remote > a.remote);
#endif
    }
    CHECK(!ipc_disconnect(c));
    return 0;
}

static int bench(int core) {
    char name[IPC_NAME_MAX];
    snprintf(name, sizeof(name), "bench.%d.%d", getpid(), core);
    ipc_endpoint_t ep;
    CHECK(!ipc_endpoint_create(4, &ep) && !ipc_publish(ep, name));
    int pid = fork();
    CHECK(pid >= 0);
    if(!pid) exit(client(name, core));
    printf("fastbench: serving core=%d\n", core);
    for(int pass=0; pass<2; pass++) {
        for(unsigned i=0; i<N+WARM; i++) {
            ipc_envelope_t env;
            CHECK(!ipc_receive(ep, &env));
            CHECK(env.msg.type == IPC_MSG_CALL && env.sender_pid == pid && env.sender_uuid);
            CHECK(env.msg.opcode == i && env.msg.args[0] == high && env.msg.args[1] == i);
            CHECK(env.msg.args[2] == 33 && env.msg.args[3] == 44);
            CHECK(!ipc_reply_scalar(env.reply, high ^ i));
        }
    }
    int status;
    CHECK(waitpid(pid, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(!ipc_endpoint_close(ep));
    return 0;
}

int main(void) {
    static sys_info_t info;
    setbuf(stdout, NULL);
    printf("fastbench: start\n");
    CHECK(!sys_get_sys_info(&info));
    CHECK(!syscall1(SYS_BIND_CORE, 0));
    CHECK(!bench(0));
    if(info.cores > 1) CHECK(!bench(1));
    printf("fastbench: PASS\n");
    return 0;
}
