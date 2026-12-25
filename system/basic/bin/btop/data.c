#include "btop.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Counters belong to the daemon, not to its PID. Never make a rate out
 * of a fresh counter, a missed reading, a restart or a wrap. */
typedef struct {
    uint32_t uuid;
    uint64_t time, in, out;
} counter;

static int rates(counter *base, counter now, uint64_t *in, uint64_t *out) {
    counter prev = *base;
    *base = now;
    if (!prev.uuid || prev.uuid != now.uuid || prev.time >= now.time ||
        prev.in > now.in || prev.out > now.out) return 0;
    uint64_t di = now.in - prev.in, dout = now.out - prev.out;
    if (di > UINT64_MAX/1000000 || dout > UINT64_MAX/1000000) return 0;
    *in += di * 1000000 / (now.time - prev.time);
    *out += dout * 1000000 / (now.time - prev.time);
    return 1;
}

/* The UI counts one cell per byte. Never let an argument inject controls
 * or part of a multi-byte sequence into that grid. */
static void plain(char *dst, size_t cap, const char *src, size_t len) {
    size_t i = 0;
    for (; i < len && i+1 < cap && src[i]; ++i) {
        unsigned char c = src[i];
        dst[i] = c >= ' ' && c < 127 ? c : '?';
    }
    dst[i] = 0;
}

static void command(bt_proc *p, const char *src, size_t len) {
    plain(p->cmd, sizeof p->cmd, src, len);
    const char *name = src;
    size_t i = 0;
    while (i < len && src[i] && src[i] != ' ' && src[i] != '\t') {
        if (src[i++] == '/') name = src+i;
    }
    plain(p->name, sizeof p->name, name, src+i-name);
    if (!*p->name) snprintf(p->name, sizeof p->name, "[%d]", p->pid);
}

#ifdef __ewokos__
#include <ewoksys/activity.h>
#include <ewoksys/fsinfo.h>
#include <ewoksys/ipc.h>
#include <ewoksys/proc.h>
#include <ewoksys/session.h>
#include <ewoksys/sys.h>
#include <ewoksys/syscall.h>

static int service(const procinfo_t *p, const char *path) {
    size_t n = strlen(path);
    return p->type == TASK_TYPE_PROC && !strncmp(p->cmd, path, n) &&
           (!p->cmd[n] || p->cmd[n] == ' ');
}

/* Same wire format as dev_cntl_by_pid, but an unavailable service must
 * not block the monitor or its keyboard loop. The reply is a nested
 * proto; only the first (aggregate) row is needed. */
static int io_read(const procinfo_t *p, counter *now) {
    proto_t arg, reply, rows;
    PF->init(&arg)->addi(&arg, ACTIVITY_CMD_IO);
    PF->init(&reply);
    int valid = 0;
    int32_t status, size;
    if (proc_check_uuid(p->pid, p->uuid) &&
        !ipc_call_bounded(p->pid, FS_CMD_DEV_CNTL, &arg, &reply, 10000) &&
        proto_read_to(&reply, &status, sizeof status) == sizeof status && !status) {
        void *payload = proto_read(&reply, &size);
        if (payload && size > 0) {
            PF->init_data(&rows, payload, size);
            void *data = proto_read(&rows, &size);
            activity_io_t total;
            if (data && size >= (int)sizeof total && !(size % sizeof total)) {
                memcpy(&total, data, sizeof total);
                if (total.pid == -1 && proc_check_uuid(p->pid, p->uuid)) {
                    now->uuid = p->uuid;
                    now->in = total.bytesIn;
                    now->out = total.bytesOut;
                    valid = 1;
                }
            }
        }
    }
    PF->clear(&arg);
    PF->clear(&reply);
    return valid;
}

static int io_rates(const procinfo_t *tasks, int n, const char *path, uint64_t stamp,
                    counter *base, uint64_t *in, uint64_t *out) {
    enum { MAX_SERVICES = 8 };
    int found = 0, valid = 1;
    *in = *out = 0;
    for (int i = 0; i < n; i++) {
        if (!service(tasks+i, path)) continue;
        if (found == MAX_SERVICES) { valid = 0; break; }
        counter now = {.time = stamp};
        if (!io_read(tasks+i, &now)) valid = 0;
        if (!rates(&base[found++], now, in, out)) valid = 0;
    }
    if (found < MAX_SERVICES && base[found].uuid) valid = 0;
    for (int i = found; i < MAX_SERVICES; ++i) base[i] = (counter){0};
    if (!valid) *in = *out = 0;
    return found && valid;
}

/* Cache public names only. Limit new lookups each frame, with decimal
 * UID fallback even if sessiond is absent or still starting. */
static void owner(bt_proc *p, const procinfo_t *daemon, int *budget) {
    static struct { int uid; char name[24]; } users[32];
    static int count;
    if (p->uid < 0) { strcpy(p->user, "kernel"); return; }
    for (int i = 0; i < count; ++i) {
        if (users[i].uid == p->uid) {
            strcpy(p->user, users[i].name);
            return;
        }
    }
    snprintf(p->user, sizeof p->user, "%d", p->uid);
    if (!daemon || !*budget || count == 32 || !proc_check_uuid(daemon->pid, daemon->uuid)) return;
    --*budget;
    proto_t in, out;
    PF->init(&in)->addi(&in, p->uid);
    PF->init(&out);
    session_info_t info;
    int32_t status;
    if (!ipc_call_bounded(daemon->pid, SESSION_GET_BY_UID, &in, &out, 5000) &&
        proto_read_to(&out, &status, sizeof status) == sizeof status) {
        if (!status && proto_read_to(&out, &info, sizeof info) == sizeof info &&
            info.uid == p->uid && info.user[0])
            plain(p->user, sizeof p->user, info.user, sizeof info.user);
        users[count].uid = p->uid;
        strcpy(users[count++].name, p->user);
    }
    PF->clear(&in);
    PF->clear(&out);
}

static int processes(bt_sample *s, const procinfo_t *tasks, int n, uint32_t limit) {
    static const char *const states[] = {
        "unused","created","sleep","wait","blocked","ready","running","zombie"
    };
    const procinfo_t *daemon = NULL;
    int budget = 8;
    struct usage { uint64_t usec; int threads; };
    struct usage *u = calloc(limit, sizeof *u);
    if (!u) return -1;
    int rows = 0;
    for (int i = 0; i < n; ++i) {
        const procinfo_t *p = tasks+i;
        if (p->type == TASK_TYPE_THREAD) {
            if ((uint32_t)p->father_pid < limit) {
                u[p->father_pid].threads++;
                u[p->father_pid].usec += p->run_usec;
            }
        } else if ((uint32_t)p->pid < limit) {
            if (service(p, "/sbin/sessiond")) daemon = p;
            ++rows;
        }
    }
    s->procs = calloc(rows ? rows : 1, sizeof *s->procs);
    if (!s->procs) { free(u); return -1; }
    for (int i = 0; i < n; ++i) {
        const procinfo_t *p = tasks+i;
        if (p->type == TASK_TYPE_THREAD || (uint32_t)p->pid >= limit) continue;
        bt_proc *row = &s->procs[s->count++];
        row->pid = p->pid;
        row->ppid = p->father_pid;
        row->uuid = p->uuid;
        row->uid = p->uid;
        row->core = p->core;
        row->threads = u[p->pid].threads + 1;
        row->cpu = (u[p->pid].usec + p->run_usec) / 1000;
        row->mem = p->heap_size;
        row->age = s->uptime > p->start_sec ? s->uptime - p->start_sec : 0;
        strcpy(row->state, (unsigned)p->state < sizeof states / sizeof *states
                           ? states[p->state] : "unknown");
        command(row, p->cmd, sizeof p->cmd);
        owner(row, daemon, &budget);
    }
    free(u);
    return 0;
}

int bt_collect(bt_sample *s) {
    sys_info_t sys;
    sys_state_t state = {0};
    if (sys_get_sys_info(&sys) < 0 || !sys.cores || sys.cores > MAX_CORE_NUM ||
        !sys.max_task_num || sys.max_task_num > INT32_MAX ||
        (int)syscall1(SYS_GET_SYS_STATE, (ewokos_addr_t)&state) < 0) return -1;

    /* One core at saturation is 100% for a process; CPU panel shows
     * mean load across all cores. Use the same managed RAM as top. */
    s->cores = sys.cores > 64 ? 64 : (int)sys.cores;
    uint64_t sum = 0;
    for (uint32_t i = 0; i < sys.cores; ++i) {
        uint64_t busy = (uint64_t)sys.core_procs[i] + sys.core_kernels[i];
        if (busy > 1000000) busy = 1000000;
        if (i < 64) s->core[i] = busy/1000;
        sum += busy;
    }
    s->cpu = sum/(1000*sys.cores);
    uint64_t heap = sys.allocable_phy_mem_top - sys.allocable_phy_mem_base;
    if (state.allocable_ram && state.allocable_ram < heap) heap = state.allocable_ram;
    s->total = heap + (state.kernel_ram ? state.kernel_ram : sys.allocable_phy_mem_base - sys.phy_offset);
    uint64_t avail = (uint64_t)state.mem.free + state.free_1k + state.mem.kfree;
    s->used = avail < s->total ? s->total - avail : 0;
    s->shared = state.mem.shared;
    s->uptime = state.kernel_usec/1000000;

    /* Use the running kernel's table bound, not a separate count that
     * could be out of date before the task snapshot is copied. */
    uint32_t limit = sys.max_task_num;
    procinfo_t *tasks = calloc(limit, sizeof *tasks);
    if (!tasks) return -1;
    int n = syscall2(SYS_GET_PROCS, limit, (ewokos_addr_t)tasks);
    if (n < 0 || (uint32_t)n > limit || processes(s, tasks, n, limit)) {
        free(tasks);
        return -1;
    }
    static counter disk[8], net[8];
    s->disk_ok = io_rates(tasks, n, "/sbin/sdfsd", state.kernel_usec, disk, &s->rd, &s->wr);
    s->net_ok = io_rates(tasks, n, "/drivers/netd", state.kernel_usec, net, &s->rx, &s->tx);
    free(tasks);
    return 0;
}

void bt_free(bt_sample *s) {
    free(s->procs);
    *s = (bt_sample){0};
}
#endif
