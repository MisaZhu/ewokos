"""Exercise kernel pin retry with deterministic writer and timer interleavings.

Run python3 tools/tests/test_ipc_shard_pin.py. The host models admission and reservation,
not the hardware memory model or endpoint dispatch.
"""
import os
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2] / "kernel/kernel/src"


def test_shard_pin():
    system = (ROOT / "system.c").read_text()
    mailbox = (ROOT / "mailbox.c").read_text()
    proc = (ROOT / "proc.c").read_text()
    begin = proc.index("static inline void proc_account_running_until(")
    accounting = proc[begin:proc.index("\n}", proc.index("void proc_budget_lock_wait(", begin)) + 2]
    pin = system[system.index("void kernel_unpin("):system.index("\n#endif", system.index("int kernel_try_pin("))]
    begin = mailbox.index("static bool retry_shard_pin(")
    retry = mailbox[begin:mailbox.index("\n}", begin) + 2]
    begin = mailbox.index("static int park(")
    park = mailbox[begin:mailbox.index("\n}", begin) + 2]
    shard = mailbox[mailbox.index("bool mailbox_try_shard("):]
    operations = shard[shard.index("bool call ="):shard.index("unsigned core =")]
    admission = shard[shard.index("if(!kernel_try_pin"):shard.index("proc_t* p =")]
    begin = shard.index("const uint8_t* src")
    snapshot = shard[begin:shard.index("\n    }", begin)]
    begin = shard.index("if(!t || !t->dispatched")
    guard = shard[begin:shard.index("goto release;", begin) + len("goto release;")]
    reserve = shard[shard.index("int rc = combined"):shard.index("if(p == get_current_proc())")]
    source = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>
#include <ipc_msg.h>
enum { CPU_MAX_CORES = 2 };
static struct { unsigned cores; } _sys_info = {1};
static struct { bool need_resched; } _cpu_cores[CPU_MAX_CORES];
static struct { unsigned active; } pins[CPU_MAX_CORES];
static int _spin;
static unsigned barriers, attempts, release_at, step;
static uint64_t now, hz;
static bool close_on_publish;

static void writer_race(int order) {
    assert(order == __ATOMIC_SEQ_CST && pins[0].active);
    ++barriers;
    if (close_on_publish) _spin = 1;
}
#define __atomic_thread_fence writer_race
""" + pin + r"""
#undef __atomic_thread_fence
static uint64_t mailbox_budget_hz(void) { return hz; }
static uint64_t mailbox_clock(void) {
    assert(!pins[0].active);
    return now += step;
}
static int attempt(unsigned core) {
    ++attempts;
    assert(!pins[core].active && attempts <= 64);
    if (attempts == release_at) _spin = 0;
    return kernel_try_pin(core);
}
#define kernel_try_pin attempt
""" + retry + r"""
#undef kernel_try_pin

typedef struct {
    struct { unsigned core; } info;
    bool run_accounting_active, mb_lock_wait;
    uint64_t run_last_start_usec, run_usec_counter, mb_start_ticks, mb_cpu_ticks;
} proc_t;
static proc_t task;
#define get_current_proc() (&task)
#define get_current_core_proc(core) (&task)
#define proc_lock_enter() ((void)0)
#define proc_lock_leave() ((void)0)
#define proc_account_now_usec() (now / 24)
""" + accounting + r"""

static bool admit(uint32_t op) {
    unsigned core = 0;
    uint64_t start = now;
    _spin = 1;
    attempts = 0;
    release_at = 1;
""" + operations + admission + r"""
    kernel_unpin(core);
    return true;
miss:
    return false;
}

static void check_snapshot(void) {
    ipc_envelope_t env = {.reply=0x9876543210abcdefULL, .msg.args={0xfedcba9876543210ULL}};
    union { ipc_envelope_t align; uint8_t data[sizeof(env)+1]; } buffer;
    uint8_t *arg = buffer.data + 1;
    __builtin_memcpy(arg, &env, sizeof(env));
    ipc_msg_result_t r = {0};
""" + snapshot + r"""
    assert(r.token == env.reply && r.value == env.msg.args[0]);
}

static bool retry(unsigned release, unsigned increment) {
    assert(!pins[0].active);
    _spin = 1;
    release_at = release;
    barriers = attempts = 0;
    step = increment;
    bool admitted = retry_shard_pin(0, now);
    assert(pins[0].active == admitted);
    if (admitted) kernel_unpin(0);
    return admitted;
}
/* Model the SVC wait interval for recovery and for escalation to the
 * global lock. Ordinary utilization continues while donation is frozen. */
static void check_budget(unsigned release) {
    now = 24;
    step = 0;
    task = (proc_t){.run_accounting_active = true};
    proc_budget_lock_wait(true);
    assert(retry(release, 1) == (release != 0));
    step = 0;
    if (!release) now += 24;
    proc_budget_lock_wait(false);
    assert(task.run_usec_counter == now / 24 && task.mb_cpu_ticks == 24);
    now += 12;
    proc_account_running_until(&task, now / 24);
    assert(task.mb_cpu_ticks == 36);
}
/* Exercise the actual cached waiter reservation and token guard. Stub
 * registration and reply mutation, checking their required order. */
enum { FALLBACK = -101 };
typedef struct { int id; } endpoint_t;
typedef struct waiter {
    struct waiter *next;
    proc_t *task;
    endpoint_t *ep;
    uint32_t conn;
    uint64_t deadline;
} waiter_t;
typedef struct {
    waiter_t *spare_waiters;
    struct { unsigned cached_waiters, cache_hits, cache_misses; } stats;
} mailbox_cpu_t;
static mailbox_cpu_t cpus[1];
static waiter_t *registered;
static unsigned commits;
#define get_core_id() 0
#define kmalloc(size) (assert(0 && "allocation under pin"), NULL)
static void register_waiter(waiter_t *w) {
    assert(!registered);
    registered = w;
}
""" + park + r"""
static int commit(bool combined, int rc) {
    assert(combined ? registered && rc == IPC_MSG_AGAIN : !registered && !rc);
    commits++;
    return rc;
}
#define commit_reply(ctx,p,combined,rc,r,t) commit(combined, rc)
static int check_reply(bool combined, endpoint_t *e, endpoint_t *target) {
    proc_t *p = &task;
    unsigned core = 0;
    struct token {
        bool dispatched, status, packet;
        proc_t *receiver;
        endpoint_t *ep;
    } token = {.dispatched=true, .receiver=p, .ep=target}, *t = &token;
    {
""" + guard + "\n" + reserve + r"""
        return rc;
    }
release:
    return FALLBACK;
}
static void check_waiter(void) {
    endpoint_t ep = {1}, other = {2};
    assert(check_reply(true, &ep, &ep) == FALLBACK && !commits);
    assert(!check_reply(false, NULL, &ep) && commits == 1);
    waiter_t spare = {0}, first = {.next=&spare, .deadline=99, .conn=7};
    cpus[0].spare_waiters = &first;
    cpus[0].stats.cached_waiters = 2;
    assert(check_reply(true, &ep, &other) == FALLBACK && commits == 1);
    assert(!registered && cpus[0].spare_waiters == &first);
    assert(check_reply(true, &ep, &ep) == IPC_MSG_AGAIN && commits == 2);
    assert(registered == &first && first.task == &task && first.ep == &ep);
    assert(!first.conn && !first.deadline && !first.next);
    assert(cpus[0].spare_waiters == &spare && cpus[0].stats.cached_waiters == 1);
    assert(cpus[0].stats.cache_hits == 1 && !cpus[0].stats.cache_misses);
}

int main(void) {
    check_waiter();
    assert(!kernel_try_pin(1) && !kernel_try_pin(CPU_MAX_CORES));
    assert(kernel_try_pin(0) && pins[0].active);
    kernel_unpin(0);
    close_on_publish = true;
    assert(!kernel_try_pin(0) && !pins[0].active);
    hz = 24000000;
    assert(!retry(1, 1) && barriers == 1);
    close_on_publish = false;
    assert(admit(EWOK_MB_REG_CALL) && attempts == 1);
    assert(!admit(EWOK_MB_REG_REPLY) && !attempts);
    assert(!admit(EWOK_MB_REG_REPLY_RECV) && !attempts);
    check_snapshot();
    assert(retry(3, 1) && attempts == 3 && barriers == 1);
    /* 24 MHz gives 12 ticks. Inspect the clock before every four tries. */
    assert(!retry(1, 12) && !attempts);
    assert(retry(4, 11) && attempts == 4);
    assert(!retry(5, 6) && attempts == 4);
    assert(retry(64, 0) && attempts == 64);
    assert(!retry(0, 0) && attempts == 64 && !barriers);
    _cpu_cores[0].need_resched = true;
    assert(!retry(1, 1) && !attempts);
    _cpu_cores[0].need_resched = false;
    now = UINT64_MAX - 1;
    assert(retry(5, 1) && attempts == 5);
    check_budget(0);
    check_budget(3);
    hz = 500000;
    assert(!retry(1, 0) && !attempts);
    puts("pin retry: publication race, rollback, deadline, cap, reschedule, wrap, budget, cached waiter, CALL-only, unaligned reply PASS");
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "pin"
        subprocess.run([os.getenv("CC", "cc"), "-std=c99", "-Wall", "-Werror",
                        "-I", ROOT.parent / "include",
                        "-I", ROOT.parents[1] / "platform/aarch64/arch/common/include",
                        "-x", "c", "-", "-o", exe], input=source, text=True, check=True)
        subprocess.run([exe], timeout=5, check=True)


if __name__ == "__main__":
    test_shard_pin()
