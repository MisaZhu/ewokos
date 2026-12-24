#ifndef EWOKSYS_ACTIVITY_STATS_H
#define EWOKSYS_ACTIVITY_STATS_H

#include <stdlib.h>
#include <ewoksys/sys.h>
#include <ewoksys/activity.h>
#include <ewoksys/proc.h>
#include <ewoksys/proto.h>
#include <ewoksys/spinlock.h>

/* One zero-initialized instance per server. No allocation on the data
 * path. Capture the owner before I/O, since the caller may exit during
 * a blocking transfer and another process may already own its pid. */
typedef struct {
    spinlock_t lock;
    activity_io_t total;
    activity_io_t* rows;
    uint32_t capacity;
} activity_stats_t;

/* Called once before workers start. If allocation fails, retain service
 * totals without blocking boot or indexing a missing per-task array. */
static inline void activity_stats_init(activity_stats_t* stats) {
    uint32_t capacity = sys_get_max_task_num();
    stats->rows = calloc(capacity, sizeof(*stats->rows));
    stats->capacity = stats->rows ? capacity : 0;
}

static inline activity_io_t activity_owner(int pid) {
    int owner = pid < 0 ? -1 : proc_getpid(pid);
    return (activity_io_t){owner, proc_get_uuid(owner), 0, 0};
}

static inline void activity_record(activity_stats_t* stats, activity_io_t owner,
        int received, int sent) {
    if(received <= 0 && sent <= 0)
        return;
    uint32_t in = received > 0 ? received : 0;
    uint32_t out = sent > 0 ? sent : 0;
    spin_lock(&stats->lock);
    stats->total.bytesIn += in;
    stats->total.bytesOut += out;
    /* proc_check_uuid only reads the shared vsyscall process table. */
    if(owner.uuid && (uint32_t)owner.pid < stats->capacity && proc_check_uuid(owner.pid, owner.uuid)) {
        activity_io_t* row = &stats->rows[owner.pid];
        if(row->uuid != owner.uuid)
            *row = owner;
        row->bytesIn += in;
        row->bytesOut += out;
    }
    spin_unlock(&stats->lock);
}

static inline int activity_snapshot(activity_stats_t* stats, proto_t* out) {
    activity_io_t* rows = malloc((stats->capacity + 1) * sizeof(*rows));
    if(!rows)
        return -1;
    unsigned count = 1;
    spin_lock(&stats->lock);
    rows[0] = stats->total;
    rows[0].pid = -1;
    for(uint32_t i = 0; i < stats->capacity; i++) {
        activity_io_t* row = &stats->rows[i];
        if(row->uuid && proc_check_uuid(i, row->uuid))
            rows[count++] = *row;
    }
    spin_unlock(&stats->lock);
    PF->add(out, rows, count * sizeof(*rows));
    free(rows);
    return 0;
}

#endif
