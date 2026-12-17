#include <ewoksys/posix_ipc.h>
#include <stdio.h>
#include <ewoksys/ipc_msg.h>

int main(void) {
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
