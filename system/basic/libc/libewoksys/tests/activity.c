#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <ewoksys/activity.h>

/* Stand-ins for the kernel's shared task table and proto output buffer.
 * Thread 11 belongs to process 10. A zero UUID means that slot is free. */
#define SYS_H
static uint32_t sys_get_max_task_num(void) { return 512; }
#define PROC_H
#define PROTO_H
static unsigned uuid = 15;
static int proc_getpid(int pid) { return pid == 11 ? 10 : pid; }
static unsigned proc_get_uuid(int pid) { return pid == 10 ? uuid : 0; }
static unsigned proc_check_uuid(int pid, unsigned old) {
    return proc_get_uuid(pid) == old ? old : 0;
}

typedef struct {
    activity_io_t rows[5];
    unsigned count;
} proto_t;

static void add(proto_t *p, void *rows, unsigned bytes) {
    assert(bytes <= sizeof(p->rows) && bytes % sizeof(activity_io_t) == 0);
    memcpy(p->rows, rows, bytes);
    p->count = bytes / sizeof(activity_io_t);
}

static struct { void (*add)(proto_t *, void *, unsigned); } pf = {add};
#define PF (&pf)
#include <ewoksys/activity_stats.h>

static activity_stats_t stats;

static void *run(void *unused) {
    (void)unused;
    for (int i = 0; i < 100000; ++i)
        activity_record(&stats, activity_owner(11), 50000, 0);
    return NULL;
}

int main(void) {
    proto_t p;
    pthread_t threads[4];
    activity_stats_init(&stats);
    assert(stats.rows && stats.capacity == sys_get_max_task_num());
    activity_record(&stats, activity_owner(10), -1, 0);
    assert(!activity_snapshot(&stats, &p) && p.count == 1);
    for (int i = 0; i < 4; ++i)
        assert(!pthread_create(&threads[i], NULL, run, NULL));
    for (int i = 0; i < 4; ++i)
        assert(!pthread_join(threads[i], NULL));
    assert(!activity_snapshot(&stats, &p));
    assert(p.count == 2 && p.rows[0].pid == -1);
    assert(p.rows[1].pid == 10 && p.rows[1].bytesIn == 20000000000ULL);

    /* An old transfer that finishes after PID reuse still contributes
     * to service totals, but must never affect the new owner. */
    activity_io_t old = activity_owner(10);
    uuid = 0;
    assert(!activity_snapshot(&stats, &p) && p.count == 1);
    uuid = 20;
    activity_record(&stats, activity_owner(10), 0, 67);
    activity_record(&stats, old, 0, 42);
    assert(!activity_snapshot(&stats, &p) && p.count == 2);
    assert(p.rows[1].bytesOut == 67 && p.rows[1].bytesIn == 0 && p.rows[1].uuid == 20);
    assert(p.rows[0].bytesOut == 109 && p.rows[0].bytesIn == 20000000000ULL);
    free(stats.rows);
    puts("IO_COUNTERS_OK");
}
