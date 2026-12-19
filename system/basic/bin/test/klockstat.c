#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ewoksys/sys.h>

/*
 * klockstat - BKL (kernel_lock) hold/wait observability.
 *
 * The kernel counts every acquisition, measures spin-wait and hold time,
 * and buckets holds by log2-usec. All counters live under the lock itself,
 * so the snapshot is consistent and the instrumentation adds no atomic.
 *
 * Usage:
 *   klockstat          snapshot since boot (or last reset)
 *   klockstat -r       snapshot, then zero the counters (open a window)
 *   klockstat -w SEC   zero, sleep SEC seconds under whatever load is
 *                      running, snapshot and print (close the window)
 *
 * UP kernels report all zeros (no BKL exists there).
 */

static void print_stats(const klock_stats_t* s, uint32_t window_sec) {
    printf("klock: acquires=%llu contended=%llu",
            (unsigned long long)s->acquires,
            (unsigned long long)s->contended);
    if(s->acquires > 0)
        printf(" (%llu%%)", (unsigned long long)(s->contended * 100 / s->acquires));
    printf("\n");
    printf("klock: wait_total=%llu us", (unsigned long long)s->wait_usec);
    if(s->contended > 0)
        printf(" avg_wait=%llu us", (unsigned long long)(s->wait_usec / s->contended));
    printf("\n");
    printf("klock: hold_total=%llu us", (unsigned long long)s->hold_usec);
    if(s->acquires > 0)
        printf(" avg_hold=%llu us", (unsigned long long)(s->hold_usec / s->acquires));
    printf(" max_hold=%llu us", (unsigned long long)s->hold_max_usec);
    if(s->hold_max_usec > 0) {
        if(s->hold_max_site == SYS_CALL_NUM)
            printf(" (site=irq/other)");
        else
            printf(" (site=syscall %llu)", (unsigned long long)s->hold_max_site);
    }
    printf("\n");
    if(window_sec > 0 && s->acquires > 0) {
        /* serialized fraction of one core's time; with N cores the BKL
           ceiling is reached when this approaches 1.0 */
        printf("klock: busy=%.3f of one core (%u s window)\n",
                (double)s->hold_usec / ((double)window_sec * 1000000.0), window_sec);
    }
    printf("klock: hold histogram (log2-usec buckets)\n");
    for(uint32_t i = 0; i < KLOCK_HIST_BUCKETS; i++) {
        if(s->hist[i] == 0)
            continue;
        if(i == 0)
            printf("  <1us      : %u\n", s->hist[i]);
        else if(i == KLOCK_HIST_BUCKETS - 1)
            printf("  >=16384us : %u\n", s->hist[i]);
        else
            printf("  [%5u,%5u)us: %u\n",
                    1u << (i - 1), 1u << i, s->hist[i]);
    }
}

int main(int argc, char** argv) {
    setbuf(stdout, NULL);
    int reset = 0;
    uint32_t window = 0;
    for(int i = 1; i < argc; i++) {
        if(strcmp(argv[i], "-r") == 0)
            reset = 1;
        else if(strcmp(argv[i], "-w") == 0 && i + 1 < argc)
            window = (uint32_t)atoi(argv[++i]);
        else {
            printf("usage: klockstat [-r] [-w SEC]\n");
            return 1;
        }
    }

    klock_stats_t s;
    if(window > 0) {
        if(sys_klock_stats(&s, 1) != 0) {
            printf("klockstat: SYS_KLOCK_STATS rejected (old kernel?)\n");
            return 1;
        }
        sleep(window);
        if(sys_klock_stats(&s, 0) != 0) {
            printf("klockstat: snapshot failed\n");
            return 1;
        }
        print_stats(&s, window);
        return 0;
    }
    if(sys_klock_stats(&s, reset) != 0) {
        printf("klockstat: SYS_KLOCK_STATS rejected (old kernel?)\n");
        return 1;
    }
    print_stats(&s, 0);
    return 0;
}