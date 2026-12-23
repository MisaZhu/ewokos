/* Standalone EwokOS SMP regression. Run schedprobe on a four-core guest.
 * SYS_GET_PROCS copies the task table under proc_lock. Never combine
 * individual SYS_PROC_INFO reads to infer simultaneous RUNNING states.
 * Sampling cannot rule out short overshoots between snapshots.
 *
 * From the repo root after building the virt SDK:
 *   sdk=system/build_aarch64/virt
 *   aarch64-none-elf-gcc -march=armv8-a -mno-outline-atomics -fPIC -O2 -std=c99 \
 *     -D__ewokos__=1 -DARCH_BOOST -I"$sdk/include" -c tools/tests/schedprobe.c -o /tmp/schedprobe.o
 *   aarch64-none-elf-ld -Ttext=100 /tmp/schedprobe.o -o /tmp/schedprobe \
 *     -L"$sdk/lib" --start-group -lewoksys -lc -lgloss -lopenlibm --end-group
 * Copy /tmp/schedprobe into bin/ in a disposable copy of the guest rootfs
 * (porting.qemu/system/build_aarch64 after make basic). Repack the copy
 * and run /bin/schedprobe in the four-core guest. Require PASS,
 * peak=2, cores_mask=14 and child=73. A timeout or missing result fails. */
#include <ewoksys/kernel_tic.h>
#include <ewoksys/sys.h>
#include <ewoksys/syscall.h>
#include <ewoksys/wait.h>
#include <procinfo.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

enum { CHILD_OK = 73, LOAD_US = 3000000, TIMEOUT_US = 10000000 };
static unsigned completed;
static uint64_t deadline;

static void *load(void *arg) {
    unsigned core = (uintptr_t)arg;
    if (syscall1(SYS_BIND_CORE, core) != core)
        return NULL;

    volatile unsigned x = core;
    uint64_t now;
    unsigned rounds = 0;
    while (kernel_tic(NULL, &now) == 0 && now < deadline) {
        for (unsigned i = 0; i < 65536; ++i)
            x = x * 1664525u + 1013904223u;
        /* Leave a slot for the third task even if yield selects us again. */
        if (++rounds % 32 == 0)
            usleep(1000);
        else
            sched_yield();
    }
    if (rounds && kernel_tic(NULL, &now) == 0 && now >= deadline)
        __atomic_fetch_or(&completed, 1u << core, __ATOMIC_RELEASE);
    return NULL;
}

static int workload(void) {
    pthread_t a, b;
    uint64_t start;
    if (kernel_tic(NULL, &start) < 0)
        return 1;
    deadline = start + LOAD_US;
    if (pthread_create(&a, NULL, load, (void *)2) != 0 ||
        pthread_create(&b, NULL, load, (void *)3) != 0)
        return 2;
    load((void *)1);
    int ra = pthread_join(a, NULL);
    int rb = pthread_join(b, NULL);
    if (__atomic_load_n(&completed, __ATOMIC_ACQUIRE) != 14)
        return 3;
    return ra == 0 && rb == 0 ? CHILD_OK : 4;
}

int main(void) {
    sys_info_t sys;
    uint64_t start, now;
    if (sys_get_sys_info(&sys) < 0 || sys.cores < 4 ||
        syscall1(SYS_BIND_CORE, 0) != 0 || kernel_tic(NULL, &start) < 0) {
        puts("schedprobe FAIL requires 4 active cores and timer");
        return 1;
    }
    int child = fork();
    if (child == 0) {
        syscall1(SYS_EXIT, workload());
        return 1;
    }
    if (child < 0) {
        puts("schedprobe FAIL fork");
        return 1;
    }
    procinfo_t *table = calloc(sys.max_task_num, sizeof(*table));
    int status = -1, peak = 0, samples = 0, contended = 0;
    unsigned seen = 0;
    while (table && kernel_tic(NULL, &now) == 0 && now - start < TIMEOUT_US) {
        int n = syscall2(SYS_GET_PROCS, sys.max_task_num, (ewokos_addr_t)table);
        if (n <= 0 || (unsigned)n > sys.max_task_num)
            break;
        int alive = 0, running = 0;
        unsigned active = 0, runnable = 0;
        /* The two workers are direct children of the workload leader. */
        for (int i = 0; i < n; ++i) {
            procinfo_t *p = &table[i];
            if (p->pid == child)
                alive = 1;
            else if (p->type != TASK_TYPE_THREAD || p->father_pid != child)
                continue;
            unsigned bit = p->core < 4 ? 1u << p->core : 0;
            if (p->state == RUNNING) {
                ++running;
                active |= bit;
            }
            if (p->state == READY || p->state == RUNNING)
                runnable |= bit;
        }
        if (!alive) {
            status = ewok_waitpid(child);
            break;
        }
        ++samples;
        if (running > peak)
            peak = running;
        /* Count coverage only when all three tasks compete for two slots. */
        if (runnable == 14 && running == 2) {
            ++contended;
            seen |= active;
        }
        usleep(1000);
    }
    free(table);
    int pass = status == CHILD_OK && peak == 2 && contended >= 10 && seen == 14;
    printf("schedprobe %s samples=%d contended=%d peak=%d cores_mask=%u child=%d\n",
           pass ? "PASS" : "FAIL", samples, contended, peak, seen, status);
    return pass ? 0 : 1;
}
