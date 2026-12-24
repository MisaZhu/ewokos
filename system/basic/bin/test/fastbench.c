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
        ipc_sched_stats_t before, after;
        CHECK(!ipc_sched_stats(&before));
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
        CHECK(!ipc_sched_stats(&after));
        unsigned slow = 0;
        for(int j=0; j<N; j++) if(sample[j] > 1000000) slow++;
        printf("fastbench: max_ns=%u over_1ms=%u direct_returns=%u remote_calls=%u remote_returns=%u\n",
            sample[N-1], slow, (unsigned)(after.direct_returns-before.direct_returns),
            (unsigned)(after.remote_calls-before.remote_calls),
            (unsigned)(after.remote_returns-before.remote_returns));
        unsigned hits = b.direct - a.direct;
        printf("fastbench: %s %s n=100 p50_ns=%u p95_ns=%u p99_ns=%u direct=%u replies=%u remote=%u\n",
               core ? "cross" : "same", fast ? "auto" : "queued",
               sample[49], sample[94], sample[98], hits,
               (unsigned)(b.reg_replies-a.reg_replies), (unsigned)(b.remote-a.remote));
#ifdef __aarch64__
        if(fast && !core) {
            CHECK(after.direct_returns > before.direct_returns);
            CHECK(hits && b.reg_replies > a.reg_replies && b.frequency);
            printf("fastbench: match_ticks=%u service_ticks=%u reply_ticks=%u hz=%u\n",
                   (unsigned)(b.match_ticks-a.match_ticks), (unsigned)(b.service_ticks-a.service_ticks),
                   (unsigned)(b.reply_ticks-a.reply_ticks), (unsigned)b.frequency);
        }
        if(fast && core) {
            CHECK(!hits && b.remote > a.remote);
            CHECK(after.remote_calls > before.remote_calls && after.remote_returns > before.remote_returns);
            CHECK(after.direct_returns == before.direct_returns);
        }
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
        ipc_envelope_t env;
        CHECK(!ipc_receive(ep, &env));
        for(unsigned i=0; i<N+WARM; i++) {
            CHECK(env.msg.type == IPC_MSG_CALL && env.sender_pid == pid && env.sender_uuid);
            CHECK(env.msg.opcode == i && env.msg.args[0] == high && env.msg.args[1] == i);
            CHECK(env.msg.args[2] == 33 && env.msg.args[3] == 44);
            if(i+1 == N+WARM) CHECK(!ipc_reply_scalar(env.reply, high ^ i));
            else CHECK(!ipc_reply_receive(ep, env.reply, high ^ i, &env));
        }
    }
    int status;
    CHECK(waitpid(pid, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(!ipc_endpoint_close(ep));
    return 0;
}

#ifdef __aarch64__
static ipc_core_stats_t old_core, new_core;

/* The scheduler may wake a sleeper early. Measure the same tick clock
 * that advances refill deadlines and wait for the full observation window. */
static int sleep_window(unsigned usec) {
    uint64_t start, now;
    CHECK(!kernel_tic(NULL, &start));
    now = start;
    for(unsigned i=0; i<64 && now-start < usec; i++) {
        usleep(usec - (unsigned)(now-start));
        CHECK(!kernel_tic(NULL, &now) && now >= start);
    }
    CHECK(now-start >= usec);
    return 0;
}

static int periodic_client(const char* name, unsigned core) {
    CHECK(syscall1(SYS_BIND_CORE, core) == core);
    ipc_conn_t c;
    ipc_sched_stats_t s;
    ewokos_addr_t result;
    CHECK(!ipc_connect(name, &c));
    CHECK(ipc_set_periodic_budget(0, 1000) == IPC_MSG_INVALID);
    CHECK(ipc_set_periodic_budget(2000, 1000) == IPC_MSG_INVALID);
    CHECK(!ipc_set_periodic_budget(5000, 10000));
    CHECK(!ipc_sched_stats(&s) && s.available_us == 5000);
    CHECK(!ipc_call_donate(c, 0, 0,0,0,0, &result) && result == high);
    CHECK(!sleep_window(32000));
    CHECK(!ipc_sched_stats(&s) && s.available_us == 5000);
    CHECK(!ipc_set_budget(0));
    CHECK(!sleep_window(12000));
    CHECK(!ipc_sched_stats(&s) && !s.available_us);
    for(unsigned i=1; i<=32; i++) {
        CHECK(!ipc_fast_call(c, i, 0,0,0,0, &result) && result == i);
    }
    CHECK(ipc_follow_service(c) == (int)core);
    CHECK(!ipc_disconnect(c));
    return 0;
}

static int adaptive(unsigned core) {
    ipc_endpoint_t ep;
    char name[IPC_NAME_MAX];
    snprintf(name, sizeof(name), "adapt.%d", getpid());
    CHECK(!ipc_endpoint_create(2, &ep) && !ipc_publish(ep, name));
    CHECK(!ipc_server_bind(ep, 0));
    CHECK(ipc_server_adaptive(ep, 2) == IPC_MSG_INVALID);
    CHECK(!ipc_server_adaptive(ep, 1));
    ipc_sched_stats_t before, after;
    CHECK(!ipc_sched_stats(&before));
    CHECK(!ipc_core_stats(core, &old_core));
    int pid = fork();
    CHECK(pid >= 0);
    if(!pid) exit(periodic_client(name, core));
    ipc_envelope_t env;
    CHECK(!ipc_receive(ep, &env) && !env.msg.opcode && env.sender_pid == pid);
    CHECK(!ipc_sched_stats(&after) && after.donations > before.donations);
    /* Ignore refills before the receiver actually accepted the donation. */
    CHECK(!ipc_core_stats(core, &new_core));
    uint64_t at_accept = new_core.refills;
    CHECK(!sleep_window(35000));
    CHECK(!ipc_core_stats(core, &new_core));
    CHECK(new_core.refills > at_accept && new_core.refills > old_core.refills);
    CHECK(!ipc_reply_receive(ep, env.reply, high, &env));
    for(unsigned i=1; i<=32; i++) {
        CHECK(env.msg.opcode == i && env.sender_pid == pid);
        if(i < 32) CHECK(!ipc_reply_receive(ep, env.reply, i, &env));
        else CHECK(!ipc_reply_scalar(env.reply, i));
    }
    int status;
    CHECK(waitpid(pid, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(!ipc_core_stats(core, &new_core));
    CHECK(!core || new_core.migrations > old_core.migrations);
    CHECK(new_core.local_matches > old_core.local_matches && new_core.cache_hits);
    CHECK(!ipc_server_adaptive(ep, 0) && !ipc_endpoint_close(ep));
    printf("fastbench: adaptive PASS core=%u migrations=%u refills=%u\n", core,
        (unsigned)(new_core.migrations-old_core.migrations),
        (unsigned)(new_core.refills-old_core.refills));
    return 0;
}

/* A full one-slot FIFO parks writers. A single pop wakes them together. */
static int burst(void) {
    CHECK(!syscall1(SYS_BIND_CORE, 0));
    ipc_endpoint_t ep, barrier;
    char name[IPC_NAME_MAX], ready[IPC_NAME_MAX];
    snprintf(name, sizeof(name), "burst.%d", getpid());
    snprintf(ready, sizeof(ready), "ready.%d", getpid());
    CHECK(!ipc_endpoint_create(1, &ep) && !ipc_publish(ep, name));
    CHECK(!ipc_endpoint_create(3, &barrier) && !ipc_publish(barrier, ready));
    int children[3];
    for(int i=0; i<3; i++) {
        children[i] = fork();
        CHECK(children[i] >= 0);
        if(!children[i]) {
            ipc_conn_t c, b;
            CHECK(syscall1(SYS_BIND_CORE, 1) == 1);
            CHECK(!ipc_connect(name, &c) && !ipc_connect(ready, &b));
            CHECK(!ipc_send_scalar(b, i, 0,0,0,0));
            CHECK(!ipc_send_scalar(c, i, 0,0,0,0));
            exit(0);
        }
    }
    ipc_envelope_t env;
    for(int i=0; i<3; i++) CHECK(!ipc_receive(barrier, &env));
    usleep(50000);
    CHECK(!ipc_core_stats(1, &old_core));
    unsigned mask = 0;
    for(int i=0; i<3; i++) {
        CHECK(!ipc_receive(ep, &env) && env.msg.opcode < 3);
        mask |= 1u << env.msg.opcode;
    }
    CHECK(mask == 7);
    for(int i=0; i<3; i++) {
        int status;
        CHECK(waitpid(children[i], &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    }
    CHECK(!ipc_core_stats(1, &new_core));
    CHECK(new_core.coalesced > old_core.coalesced && new_core.peak >= 2);
    CHECK(new_core.posted == new_core.kicks + new_core.coalesced && !new_core.pending);
    CHECK(!ipc_endpoint_close(ep) && !ipc_endpoint_close(barrier));
    printf("fastbench: batch PASS posted=%u kicks=%u coalesced=%u\n",
        (unsigned)(new_core.posted-old_core.posted), (unsigned)(new_core.kicks-old_core.kicks),
        (unsigned)(new_core.coalesced-old_core.coalesced));
    return 0;
}

static int funded_client(const char* name, int core) {
    ipc_conn_t c;
    ipc_sched_stats_t s;
    ewokos_addr_t result;
    CHECK(!ipc_connect(name, &c));
    CHECK(ipc_follow_service(c) == core);
    CHECK(ipc_set_budget(IPC_BUDGET_MAX_US+1) == IPC_MSG_INVALID);
    CHECK(!ipc_set_budget(0));
    CHECK(ipc_call_donate(c, 1, 0,0,0,0, &result) == IPC_MSG_LIMIT);
    CHECK(!ipc_set_budget(IPC_BUDGET_MAX_US));
    CHECK(!ipc_call_donate(c, 2, 0,0,0,0, &result) && result == high);
    CHECK(!ipc_sched_stats(&s) && s.available_us < IPC_BUDGET_MAX_US && s.available_us);
    CHECK(!ipc_set_budget(1));
    CHECK(!ipc_call_donate(c, 3, 0,0,0,0, &result) && result == 3);
    CHECK(!ipc_sched_stats(&s) && !s.available_us);
    CHECK(!ipc_set_budget(IPC_BUDGET_MAX_US));
    CHECK(ipc_call_donate(c, 4, 0,0,0,0, &result) == IPC_MSG_CLOSED);
    CHECK(!ipc_sched_stats(&s) && s.available_us);
    CHECK(!ipc_set_budget(0));
    return 0;
}

static int schedcheck(int core) {
    char name[IPC_NAME_MAX];
    snprintf(name, sizeof(name), "fund.%d", getpid());
    ipc_endpoint_t ep;
    ipc_sched_stats_t a, b;
    CHECK(!ipc_endpoint_create(2, &ep) && !ipc_publish(ep, name));
    CHECK(ipc_server_bind(ep, ~0u) == IPC_MSG_INVALID);
    CHECK(ipc_server_bind(ep, core) == core);
    CHECK(!ipc_sched_stats(&a));
    int pid = fork();
    CHECK(pid >= 0);
    if(!pid) {
        if(core && syscall1(SYS_BIND_CORE, 0)) exit(1);
        exit(funded_client(name, core));
    }
    CHECK(!syscall2(SYS_PROC_PRIORITY, getpid(), 7));
    ipc_envelope_t env;
    CHECK(!ipc_receive(ep, &env) && env.msg.opcode == 2);
    CHECK(!ipc_sched_stats(&b) && b.borrowed_us && b.base_priority == 7 && b.effective_priority == 0);
    CHECK(!ipc_reply_scalar(env.reply, high));
    CHECK(!ipc_sched_stats(&b) && !b.borrowed_us && b.effective_priority == 7);
    CHECK(!ipc_receive(ep, &env) && env.msg.opcode == 3);
    for(volatile unsigned i=0; i<5000; i++) {}
    CHECK(!ipc_sched_stats(&b) && !b.borrowed_us && b.effective_priority == 7);
    CHECK(!ipc_reply_scalar(env.reply, 3));
    /* Poll instead of parking to force a queued donation. Revoke it
     * after delivery and check that both sides recover their context. */
    int rc;
    while((rc = ipc_try_receive(ep, &env)) == IPC_MSG_AGAIN) usleep(100);
    CHECK(!rc && env.msg.opcode == 4);
    CHECK(!ipc_sched_stats(&b) && b.borrowed_us && b.effective_priority == 0);
    CHECK(!ipc_endpoint_close(ep));
    CHECK(!ipc_sched_stats(&b) && !b.borrowed_us && b.effective_priority == 7);
    int status;
    CHECK(waitpid(pid, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(!ipc_sched_stats(&b) && b.donations-a.donations == 3 && b.boosts > a.boosts);
    CHECK(b.exhausted-a.exhausted == 1 && b.charged_us > a.charged_us && b.follows > a.follows);
    CHECK(!syscall2(SYS_PROC_PRIORITY, getpid(), a.base_priority));
    printf("fastbench: scheduling PASS core=%d charged_us=%u\n", core, (unsigned)(b.charged_us-a.charged_us));
    return 0;
}
#endif

int main(void) {
    static sys_info_t info;
    setbuf(stdout, NULL);
    printf("fastbench: start\n");
    CHECK(!sys_get_sys_info(&info));
    CHECK(!syscall1(SYS_BIND_CORE, 0));
    CHECK(!bench(0));
    if(info.cores > 1) CHECK(!bench(1));
#ifdef __aarch64__
    CHECK(!schedcheck(info.cores > 1 ? 1 : 0));
    CHECK(ipc_core_stats(~0u, &new_core) == IPC_MSG_INVALID);
    CHECK(!adaptive(info.cores > 1 ? 1 : 0));
    if(info.cores > 1) CHECK(!burst());
    for(unsigned c=0; c<info.cores; c++) {
        CHECK(!ipc_core_stats(c, &new_core) && new_core.frequency);
        for(unsigned i=0; i<IPC_TRACE_STAGES; i++) {
            ipc_stage_stats_t* stage = &new_core.stage[i];
            unsigned sum = 0;
            for(unsigned b=0; b<IPC_TRACE_BINS; b++) sum += stage->bins[b];
            CHECK(sum == stage->samples);
            if(!c && i<=IPC_TRACE_MATCH) CHECK(sum);
            if(info.cores > 1 && ((!c && (i==IPC_TRACE_REQUEST_WAKE || i==IPC_TRACE_REQUEST_RUN)) ||
                (c==1 && (i==IPC_TRACE_REPLY_WAKE || i==IPC_TRACE_REPLY_RUN)))) CHECK(sum);
        }
    }
#endif
    /* Check aggregation after both cores have issued mailbox syscalls. */
    static sys_state_t state;
    CHECK(!syscall1(SYS_GET_SYS_STATE, (ewokos_addr_t)&state));
    uint32_t total = 0;
    for(unsigned i=0; i<SYS_CALL_NUM; i++) total += state.svc_counter[i];
    CHECK(total == state.svc_total && state.svc_counter[SYS_IPC_MSG] >= 4*(N+WARM));
    printf("fastbench: PASS\n");
    return 0;
}
