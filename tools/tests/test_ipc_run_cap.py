"""Exercise real proc_get_next_ready with a deterministic local FIFO.

Only the non-mailbox selection path is simulated. This does not model SMP
interleavings, context switches or the separate direct handoff path.
"""
import os
from pathlib import Path
import subprocess
import tempfile

KERNEL = Path(__file__).resolve().parents[2] / "kernel/kernel"


def test_run_cap():
    proc = (KERNEL / "src/proc.c").read_text()
    header = (KERNEL / "include/kernel/proc.h").read_text()
    begin = header.index("static inline uint64_t proc_process_id(")
    identity = header[begin:header.index("\n}", begin) + 2]
    start = proc.index("#define PROC_RUN_CAP ")
    selection = proc[start:proc.index("\nstatic inline void proc_unready_locked(", start)]
    source = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
enum { READY, RUNNING, BLOCK, N = 70 };
typedef struct { unsigned refs; uint64_t process_id; } space_t;
typedef struct {
    struct { int pid, state; } info;
    space_t *space;
    int ready_item;
    bool is_core_idle_proc;
} proc_t;
typedef struct { proc_t *items[N]; unsigned head, num; } queue_t;
static queue_t _ready_queue[1], _mail_inbox[1];
static struct { proc_t *idle_proc; } _cpu_cores[3];
static struct { unsigned cores; } _sys_info = {3};
static proc_t *running[3];
static unsigned locked, pops;
#define proc_lock_enter() assert(!locked++)
#define proc_lock_leave() assert(locked-- == 1)
#define get_core_id() 0
#define get_current_core_proc(i) running[i]
#define get_current_proc() running[0]
#define drain_mailbox_locked(i) assert(0)
static void queue_link(queue_t *q, int *item, proc_t *p) {
    assert(item == &p->ready_item && q->num < N);
    q->items[(q->head + q->num++) % N] = p;
}
static proc_t *queue_pop(queue_t *q) {
    assert(locked && q->num);
    ++pops;
    --q->num;
    return q->items[q->head++ % N];
}
""" + identity + "\n" + selection + r"""
static void add(proc_t *p) {
    queue_link(_ready_queue, &p->ready_item, p);
}
static void check(proc_t *want, unsigned scans, unsigned left) {
    pops = 0;
    assert(proc_get_next_ready() == want);
    assert(!locked && pops == scans && _ready_queue->num == left);
}
int main(void) {
    space_t owner = {67, 1}, other = {3, 0x100000001ULL};
    proc_t a = {.info={11,RUNNING},.space=&owner};
    proc_t b = {.info={12,RUNNING},.space=&owner};
    proc_t c = {.info={13,READY},.space=&owner};
    proc_t d = {.info={14,READY},.space=&other};
    check(NULL, 0, 0);
    running[1] = &a;
    running[0] = &b;
    add(&c);
    check(&c, 1, 0);  /* local replacement frees its slot */
    check(&b, 0, 0);
    running[0] = NULL;
    running[2] = &b;
    add(&c);
    check(NULL, 1, 1);
    add(&d);
    check(&d, 2, 1);  /* process identity includes high 32 bits */
    b.info.state = BLOCK;
    check(&c, 1, 0);
    b.info.state = RUNNING;
    c.info.state = RUNNING;
    running[0] = &c;
    check(NULL, 0, 0);  /* fallback must honor the same cap */
    running[0] = NULL;
    c.info.state = BLOCK;
    add(&c);
    check(NULL, 1, 0);

    proc_t tasks[65];
    for (unsigned i = 0; i < 65; ++i) {
        tasks[i] = (proc_t){.info={20+i, READY},.space=&owner};
        add(&tasks[i]);
    }
    check(NULL, 64, 65);
    /* The untouched 65th task must lead the next scan. */
    running[2] = NULL;
    check(&tasks[64], 1, 64);
    for (unsigned i = 0; i < 64; ++i) check(&tasks[i], 1, 63-i);
    puts("PASS run cap, local replacement, fallback, bounded rotation and FIFO");
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp) / "run-cap"
        subprocess.run([os.getenv("CC", "cc"), "-std=c99", "-Wall", "-Werror",
                        "-x", "c", "-", "-o", binary], input=source,
                       text=True, check=True)
        subprocess.run([binary], timeout=5, check=True)


if __name__ == "__main__":
    test_run_cap()
