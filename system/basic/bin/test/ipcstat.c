#include <ewoksys/posix_ipc.h>
#include <stdio.h>
#include <ewoksys/syscall.h>
#include <ewoksys/ipc_msg.h>

static void core_stats(void) {
    static const char* names[] = {"lock", "match", "request_wake", "request_run",
        "service", "reply_wake", "reply_run"};
    static ipc_core_stats_t s;
    for(unsigned c=0; !ipc_core_stats(c, &s); c++) {
        printf("ipcstat: core=%u posted=%u kicks=%u merged=%u drained=%u pending=%u peak=%u hits=%u misses=%u migrations=%u refills=%u\n",
            c, (unsigned)s.posted, (unsigned)s.kicks, (unsigned)s.coalesced,
            (unsigned)s.drained, s.pending, (unsigned)s.peak, (unsigned)s.cache_hits,
            (unsigned)s.cache_misses, (unsigned)s.migrations, (unsigned)s.refills);
        ipc_shard_stats_t shard;
        if(!syscall3(SYS_IPC_MSG, EWOK_MB_SHARD_STATS, c, (ewokos_addr_t)&shard))
            printf("ipcstat: core=%u shard_calls=%u shard_replies=%u fallback=%u\n",
                c, (unsigned)shard.calls, (unsigned)shard.replies, (unsigned)shard.fallback);
        for(unsigned i=0; i<IPC_TRACE_STAGES; i++) {
            ipc_stage_stats_t* t = &s.stage[i];
            if(!t->samples || !s.frequency) continue;
            uint64_t sum = 0;
            unsigned b = 0;
            for(; b<IPC_TRACE_BINS; b++) {
                sum += t->bins[b];
                if(sum*100 >= t->samples*99) break;
            }
            printf("ipcstat: core=%u stage=%s n=%u p99_us%s%u max_us=%u\n",
                c, names[i], (unsigned)t->samples, b>=IPC_TRACE_BINS-1 ? ">" : "<=",
                1u << (b>=IPC_TRACE_BINS-1 ? IPC_TRACE_BINS-2 : b),
                (unsigned)(t->max_ticks*1000000/s.frequency));
        }
    }
}

int main(void) {
    core_stats();
    ipc_packet_stats_t s;
    if(ipc_packet_stats(&s))
        return 1;
    printf("ipcstat: packets since boot\nsubmitted %u received %u replies %u loans %u timeouts %u wait sleeps %u\n",
            s.submitted, s.received, s.replies, s.borrowed, s.expired, s.waits);
    ipc_fast_stats_t f;
    if(ipc_fast_stats(&f)) return 1;
    printf("ipcstat: attempts=%u direct=%u remote=%u reg_replies=%u combined=%u call_hits=%u packet_hits=%u payload_bytes=%u\n",
        (unsigned)f.attempts, (unsigned)f.direct, (unsigned)f.remote, (unsigned)f.reg_replies,
        (unsigned)f.combined, (unsigned)f.call_hits, (unsigned)f.packet_hits, (unsigned)f.payload_bytes);
    ipc_sched_stats_t r;
    if(ipc_sched_stats(&r)) return 1;
    printf("ipcstat: direct_returns=%u remote_calls=%u remote_returns=%u boosts=%u donations=%u exhausted=%u charged_us=%u binds=%u follows=%u\n",
        (unsigned)r.direct_returns, (unsigned)r.remote_calls, (unsigned)r.remote_returns,
        (unsigned)r.boosts, (unsigned)r.donations, (unsigned)r.exhausted,
        (unsigned)r.charged_us, (unsigned)r.binds, (unsigned)r.follows);
    ipc_transport_stats_t t;
    if(ipc_transport_stats(&t)) return 1;
    printf("ipcstat: objects=%u handles=%u queued=%u live=%u uid=%u peak=%u denied=%u audit_errors=%u\n",
        t.objects, t.handles, t.messages, t.live_bytes, t.uid_bytes, t.peak_bytes,
        t.violations, t.audit_errors);
    printf("ipcstat: cached=%u hits=%u misses=%u trimmed=%u grow=%u shrink=%u watches=%u delivered=%u filtered=%u\n",
        t.pool_bytes, t.hits, t.misses, t.trims, t.grows, t.shrinks,
        t.subscriptions, t.delivered, t.filtered);
    return t.audit_errors != 0;
}
