/*
 * driver_async.c - everything vfsd sends to mount drivers (close/dup/kids).
 *
 * A mount driver is just another process: any process may mount, and a
 * mounted one may disable its ipc, stay busy for good, never answer, or
 * die. None of that may cost vfsd a thread or cost the clients of OTHER
 * drivers anything, so no call in here ever parks in the kernel - they all
 * carry IPC_NO_WAIT (see ipc_call_try) and run on vfsd's own clock:
 *
 *  - close/dup notifications need no reply. They are queued on a lane per
 *    driver and ONE dispatcher thread offers each lane's head job to its
 *    driver without waiting. A refused lane backs off on its own; the
 *    other lanes do not notice.
 *  - a directory listing (kids) needs a reply and a thread has one reply
 *    slot, so each lane with listings to fetch borrows a short-lived
 *    thread of its own for them, with a budget.
 *  - the few round trips a handler must make itself (pipe dup/dup2, clone
 *    fallback) are bounded by a budget and by how many may be out at once
 *    per driver.
 *
 * What a handler thread spends waiting is paid by whoever waits for that
 * handler - for VFS_PROC_CLONE that is core, and behind core every fork
 * and exit in the system. The system's own drivers (root's, and those init
 * starts as the sys service account) get those budgets. Anybody may mount,
 * though (a session's console device, a user's own file system), and a
 * budget per driver bounds nothing when a fresh driver costs a fork: for a
 * driver of any other uid no handler thread waits at all. Its requests are
 * offered once, or left to its lane, and its listings share a small part of
 * the fetch threads and of the waiting places (see driver_trusted()).
 *
 * Outbound IPC never happens while _vfs_lock is held (see the lock rules
 * in vfsd.h).
 */
#include "vfsd.h"
#include <ewoksys/ipc_router.h>
#include <ewoksys/syscall.h>
#include <ewoksys/kernel_tic.h>

driver_async_worker_t _driver_async_worker = {0};

/* ---- job lists ---- */

/* the head every job type starts with (see vfsd.h) */
typedef struct driver_job {
    driver_async_job_type_t job_type;
    struct driver_job* next;
} driver_job_t;

typedef struct {
    driver_job_t* head;
    driver_job_t* tail;
    uint32_t num;
} jobq_t;

static void jobq_push(jobq_t* q, void* p) {
    driver_job_t* job = (driver_job_t*)p;
    job->next = NULL;
    if(q->tail != NULL)
        q->tail->next = job;
    else
        q->head = job;
    q->tail = job;
    q->num++;
}

static void jobq_push_head(jobq_t* q, void* p) {
    driver_job_t* job = (driver_job_t*)p;
    job->next = q->head;
    q->head = job;
    if(q->tail == NULL)
        q->tail = job;
    q->num++;
}

static void* jobq_pop(jobq_t* q) {
    driver_job_t* job = q->head;
    if(job == NULL)
        return NULL;
    q->head = job->next;
    if(q->head == NULL)
        q->tail = NULL;
    job->next = NULL;
    q->num--;
    return job;
}

/* append all of from to to, leaving from empty */
static void jobq_move(jobq_t* to, jobq_t* from) {
    if(from->head == NULL)
        return;
    if(to->tail != NULL)
        to->tail->next = from->head;
    else
        to->head = from->head;
    to->tail = from->tail;
    to->num += from->num;
    from->head = NULL;
    from->tail = NULL;
    from->num = 0;
}

/* ---- requests ---- */

#define REQ_ITEM_SIZE(sz) (4U + (((uint32_t)(sz) + 3U) & ~3U))

/*
 * proto add() drops an item it has no memory for and says nothing, and a
 * driver handed the remains would read zeros for the missing fields (fd 0,
 * node 0). Every request here is some ints around one fsinfo_t: only send
 * it when all of it is there.
 */
static bool driver_req_whole(const proto_t* in, uint32_t ints) {
    return in->size == ints * REQ_ITEM_SIZE(sizeof(int32_t)) +
            REQ_ITEM_SIZE(sizeof(fsinfo_t));
}

static bool driver_close_req(proto_t* in, int32_t pid, int32_t owner_pid,
        int32_t fd, const file_t* file) {
    PF->init(in)->addi(in, fd)->addi(in, (int32_t)file->fsinfo.node)->
        add(in, &file->fsinfo, sizeof(fsinfo_t))->
        addi(in, pid)->addi(in, owner_pid);
    return driver_req_whole(in, 4);
}

static bool driver_dup_req(proto_t* in, int32_t from_pid, int32_t from_fd,
        int32_t dup_pid, int32_t dup_fd, const file_t* file) {
    PF->init(in)->addi(in, from_fd)->addi(in, dup_fd)->
        addi(in, (int32_t)file->fsinfo.node)->
        add(in, &file->fsinfo, sizeof(fsinfo_t))->
        addi(in, from_pid)->addi(in, dup_pid);
    return driver_req_whole(in, 5);
}

/* ---- driver health ---- */

/*
 * What vfsd remembers about a driver that let it down, so the next thread
 * does not have to find out the same way:
 *  - sync_n / sync_stalled: handler threads out waiting on a synchronous
 *    round trip to it. IPC_MULTI_TASK gives every request its own thread,
 *    and the per-proc task cap is all the threads vfsd has; a driver may
 *    hold DRIVER_SYNC_INFLIGHT_MAX of them for one budget each, and once a
 *    round trip ran out of budget only ONE at a time (the probe that
 *    notices the driver is back), and no sooner than
 *    DRIVER_SYNC_PROBE_GAP_US after the last one gave up, until one gets
 *    through again. Everybody else still offers the request, once, without
 *    waiting: that costs nothing, and the first offer the driver takes
 *    clears the mark. Without the gap a thread with several fds on the
 *    driver (a dup2 loop) would spend a full budget on every one of them.
 *  - kids_stalled: a listing ran out of budget. Requests for its unloaded
 *    directories still queue a fetch but no longer wait for it.
 * A slot is free again as soon as it has nothing to remember.
 */
#define DRIVER_HEALTH_SLOTS      64
#define DRIVER_SYNC_INFLIGHT_MAX 8
#define DRIVER_SYNC_BUDGET_US    1000000U
#define DRIVER_SYNC_PROBE_GAP_US 1000000U
/* everything one VFS_PROC_CLONE may spend waiting for drivers, all of them
 * together; stays well inside the budget core gives the whole call */
#define CLONE_DRIVER_WAIT_US     1000000U

typedef struct {
    int32_t  pid; /* 0: free */
    int32_t  sync_n;
    uint8_t  sync_stalled;
    uint8_t  kids_stalled;
    uint8_t  full_logged;
    uint64_t probe_at; /* when the last round trip gave up, 0: unknown */
} driver_health_t;

static driver_health_t _health[DRIVER_HEALTH_SLOTS];
static pthread_mutex_t _health_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t _health_used = 0; /* slots in use; read unlocked as a hint only */

/* now on the kernel clock, usec; 0: no clock */
uint64_t driver_clock(void) {
    uint64_t now = 0;
    if(kernel_tic(NULL, &now) != 0)
        return 0;
    return now;
}

/*
 * What is left of a budget that started at since (a driver_clock()).
 * Without a clock all of it: the caller's own count of what it slept and
 * the per-driver marks are the bound then.
 */
static uint32_t driver_budget_left(uint64_t since, uint32_t budget_us) {
    uint64_t now = driver_clock();
    if(since == 0 || now <= since)
        return budget_us;
    if((now - since) >= budget_us)
        return 0;
    return budget_us - (uint32_t)(now - since);
}

/*
 * May a handler thread wait for this driver? Only for the system's own:
 * root's, and those of the sys service account (uid 1) init runs every
 * driver of the base system as - the same line libewoksys draws for the
 * device calls it reserves to the system. Asked every time, not remembered:
 * the answer has to be about the process that holds the pid now.
 */
#define DRIVER_SYSTEM_UID_MAX 1
bool driver_trusted(int32_t pid) {
    procinfo_t info;
    if(pid <= 0 || proc_info(pid, &info) != 0)
        return false;
    return info.uid <= DRIVER_SYSTEM_UID_MAX;
}

/*
 * A failing driver is reported, not transcribed: a line per fd per fork is
 * what a driver that takes nothing would otherwise get out of vfsd. One
 * report a second; *kept is how many were held back since the last one.
 */
bool driver_log_due(uint32_t* kept) {
    static uint64_t at = 0;
    static uint32_t held = 0;
    uint64_t now = driver_clock();
    bool due;

    pthread_mutex_lock(&_health_lock);
    due = (now == 0 || at == 0 || now < at || (now - at) >= 1000000U);
    if(due) {
        *kept = held;
        held = 0;
        at = now;
    }
    else {
        held++;
    }
    pthread_mutex_unlock(&_health_lock);
    return due;
}

/* caller must hold _health_lock */
static driver_health_t* health_get(int32_t pid, bool create) {
    driver_health_t* spare = NULL;
    for(int i = 0; i < DRIVER_HEALTH_SLOTS; i++) {
        if(_health[i].pid == pid)
            return &_health[i];
        if(spare == NULL && _health[i].pid == 0)
            spare = &_health[i];
    }
    if(!create || spare == NULL)
        return NULL;
    memset(spare, 0, sizeof(driver_health_t));
    spare->pid = pid;
    _health_used++;
    return spare;
}

/* caller must hold _health_lock */
static void health_settle(driver_health_t* h) {
    if(h->sync_n <= 0 && !h->sync_stalled && !h->kids_stalled) {
        memset(h, 0, sizeof(driver_health_t));
        _health_used--;
    }
}

/*
 * May this thread WAIT for the driver, and be counted as doing so? When
 * not, the caller still makes its one offer. probe: the caller may be the
 * one that finds out whether a stalled driver is back, at the price of a
 * whole budget when it is not.
 */
static bool sync_acquire(int32_t pid, bool probe) {
    bool ok = false;
    bool log = false;
    uint64_t now = driver_clock();

    pthread_mutex_lock(&_health_lock);
    driver_health_t* h = health_get(pid, true);
    /* no slot left to count it in: do not park a thread uncounted */
    if(h != NULL) {
        if(!h->sync_stalled)
            ok = (h->sync_n < DRIVER_SYNC_INFLIGHT_MAX);
        else if(probe && h->sync_n == 0) /* no clock: one probe at a time is all we can do */
            ok = (now == 0 || h->probe_at == 0 || now < h->probe_at ||
                    (now - h->probe_at) >= DRIVER_SYNC_PROBE_GAP_US);
        if(ok) {
            h->sync_n++;
        }
        else if(!h->full_logged) {
            h->full_logged = 1;
            log = true;
        }
    }
    pthread_mutex_unlock(&_health_lock);
    if(log)
        klog("vfsd: driver %d is not taking requests, no waiting for it for now\n", pid);
    return ok;
}

/*
 * counted: sync_acquire() said yes. stalled: it then waited a budget worth
 * the name and the driver still had not taken the request.
 */
static void sync_release(int32_t pid, bool counted, bool stalled, int rc) {
    /* an offer nobody waited on that got nowhere: nothing learned */
    if(!counted && (rc != 0 || _health_used == 0))
        return;
    uint64_t now = stalled ? driver_clock() : 0;

    pthread_mutex_lock(&_health_lock);
    driver_health_t* h = health_get(pid, false);
    if(h != NULL) {
        if(counted && h->sync_n > 0)
            h->sync_n--;
        if(rc == 0) {
            h->sync_stalled = 0;
            h->full_logged = 0;
            h->probe_at = 0;
        }
        else if(stalled) {
            h->sync_stalled = 1;
            h->probe_at = now;
        }
        health_settle(h);
    }
    pthread_mutex_unlock(&_health_lock);
}

static void health_kids_set(int32_t pid, bool stalled) {
    if(!stalled && _health_used == 0)
        return;
    pthread_mutex_lock(&_health_lock);
    driver_health_t* h = health_get(pid, stalled);
    if(h != NULL) {
        h->kids_stalled = stalled ? 1 : 0;
        health_settle(h);
    }
    pthread_mutex_unlock(&_health_lock);
}

static bool health_kids_stalled(int32_t pid) {
    bool stalled = false;
    if(_health_used == 0)
        return false;
    pthread_mutex_lock(&_health_lock);
    driver_health_t* h = health_get(pid, false);
    if(h != NULL)
        stalled = (h->kids_stalled != 0);
    pthread_mutex_unlock(&_health_lock);
    return stalled;
}

/* the driver is gone: a later process with its pid starts with a clean record */
static void health_forget(int32_t pid) {
    if(_health_used == 0)
        return;
    pthread_mutex_lock(&_health_lock);
    driver_health_t* h = health_get(pid, false);
    if(h != NULL) {
        h->sync_stalled = 0;
        h->kids_stalled = 0;
        h->full_logged = 0;
        h->probe_at = 0;
        health_settle(h); /* threads still out on it release the slot themselves */
    }
    pthread_mutex_unlock(&_health_lock);
}

/*
 * One round trip from a handler thread's UNLOCKED phase, waiting at most
 * max_wait_us for the driver to take the request - and not at all for a
 * driver that is not the system's, or that the health table says not to wait
 * for: those get one offer. 0 when the driver took it, IPC_ERROR_RETRY
 * when it would not (in time), another negative when it cannot.
 */
static int driver_sync_call(int32_t mount_pid, int cmd, proto_t* in,
        uint32_t max_wait_us, bool probe) {
    uint32_t budget = DRIVER_SYNC_BUDGET_US;
    if(budget > max_wait_us)
        budget = max_wait_us;

    bool counted = (budget > 0) && driver_trusted(mount_pid) &&
            sync_acquire(mount_pid, probe);
    if(!counted)
        budget = 0;
    int rc = ipc_call_bounded(mount_pid, cmd, in, NULL, budget);
    /* a caller that had little left to wait with says nothing about the driver */
    bool stalled = counted && rc == IPC_ERROR_RETRY &&
            budget >= DRIVER_SYNC_BUDGET_US / 2;
    sync_release(mount_pid, counted, stalled, rc);
    return rc;
}

/* ---- lanes ---- */

/*
 * One lane per mount driver with work pending. Guarded by
 * _driver_async_worker.lock. A fixed table: taking a lane never allocates,
 * and 64 drivers with a backlog at the same moment is twice the mount table.
 *
 * jobs is only ever popped by the dispatcher and kids only by the lane's
 * kids thread; a lane goes back to the pool (dispatcher only) once both are
 * empty and no kids thread is attached.
 */
#define DRIVER_LANE_MAX   64
#define LANE_JOBS_MAX     4096   /* a driver that takes nothing still costs bounded memory */
#define LANE_KIDS_MAX     64
#define LANE_BURST        16     /* jobs one lane may send before the next lane's turn */
/*
 * A refusal usually means "still busy with the job just handed over": the
 * first retries only give the cpu away (the handler runs on this core),
 * after that the lane sleeps, a little longer each time.
 */
#define LANE_FAST_TRIES   16
#define LANE_STEP_MIN_US  500U
#define LANE_STEP_MAX_US  20000U
/* backed off this long on one job: nobody waits for this lane any more */
#define LANE_STALL_US     500000U

#define DRIVER_KIDS_THREADS_MAX 8
#define DRIVER_KIDS_PROBES_MAX  2  /* of those, for drivers already known stalled */
#define DRIVER_KIDS_GUESTS_MAX  2  /* of those, for drivers that are not the system's */

typedef struct {
    int32_t  pid;            /* the mount driver, 0: lane free */
    jobq_t   jobs;           /* close/dup, in order */
    jobq_t   kids;           /* listings waiting for the lane's kids thread */
    uint32_t kids_inflight;  /* directory the kids thread is asking about, 0: none */
    uint8_t  kids_active;    /* a kids thread is attached (or being created) */
    uint8_t  kids_probe;     /* ... and counts as a probe */
    uint8_t  kids_guest;     /* ... or as one for a driver that is not the system's */
    uint8_t  drop_logged;
    uint8_t  sending;        /* 1: the dispatcher is offering a job, 2: ... and the driver went away */
    uint32_t tries;          /* refusals of the head job in a row */
    uint32_t step;           /* current backoff step, usec */
    uint32_t wait;           /* usec until the next offer, 0: now */
    uint32_t stall;          /* usec backed off on the head job so far */
} driver_lane_t;

static driver_lane_t _lanes[DRIVER_LANE_MAX];
static jobq_t _orphans;            /* jobs of drivers that went away */
static uint32_t _kids_threads = 0;
static uint32_t _kids_probes = 0;
static uint32_t _kids_guests = 0;

static jobq_t _kids_results;
static pthread_mutex_t _kids_results_lock = PTHREAD_MUTEX_INITIALIZER;

/* caller must hold _driver_async_worker.lock */
static driver_lane_t* lane_get(int32_t pid, bool create) {
    driver_lane_t* spare = NULL;
    for(int i = 0; i < DRIVER_LANE_MAX; i++) {
        if(_lanes[i].pid == pid)
            return &_lanes[i];
        if(spare == NULL && _lanes[i].pid == 0)
            spare = &_lanes[i];
    }
    if(!create || spare == NULL)
        return NULL;
    memset(spare, 0, sizeof(driver_lane_t));
    spare->pid = pid;
    return spare;
}

/* caller must hold _driver_async_worker.lock */
static void lane_refused(driver_lane_t* lane) {
    if(lane->tries < LANE_FAST_TRIES) {
        lane->tries++;
        return;
    }
    uint32_t step = lane->step * 2;
    if(step < LANE_STEP_MIN_US)
        step = LANE_STEP_MIN_US;
    if(step > LANE_STEP_MAX_US)
        step = LANE_STEP_MAX_US;
    lane->step = step;
    lane->wait = step;
    if(lane->stall < LANE_STALL_US)
        lane->stall += step;
}

/* caller must hold _driver_async_worker.lock */
static void kids_thread_gone_locked(driver_lane_t* lane) {
    lane->kids_active = 0;
    if(_kids_threads > 0)
        _kids_threads--;
    if(lane->kids_probe) {
        lane->kids_probe = 0;
        if(_kids_probes > 0)
            _kids_probes--;
    }
    if(lane->kids_guest) {
        lane->kids_guest = 0;
        if(_kids_guests > 0)
            _kids_guests--;
    }
}

static void driver_async_wake(pthread_t tid) {
    if(tid != 0)
        proc_wakeup_by((int32_t)tid, VFSD_WAKE_TOKEN_DRIVER_ASYNC);
}

/* ---- clone dup completion context ---- */

clone_dup_ctx_t* clone_dup_ctx_create(void) {
    clone_dup_ctx_t* ctx = (clone_dup_ctx_t*)calloc(1, sizeof(clone_dup_ctx_t));
    if(ctx == NULL)
        return NULL;
    pthread_mutex_init(&ctx->lock, NULL);
    ctx->refs = 1;
    return ctx;
}

static void clone_dup_ctx_ref(clone_dup_ctx_t* ctx) {
    if(ctx != NULL)
        __atomic_add_fetch(&ctx->refs, 1, __ATOMIC_RELAXED);
}

void clone_dup_ctx_unref(clone_dup_ctx_t* ctx) {
    if(ctx == NULL)
        return;
    if(__atomic_sub_fetch(&ctx->refs, 1, __ATOMIC_ACQ_REL) == 0) {
        pthread_mutex_destroy(&ctx->lock);
        free(ctx);
    }
}

static void clone_dup_ctx_complete(clone_dup_ctx_t* ctx) {
    pthread_t waiter = 0;

    if(ctx == NULL)
        return;

    pthread_mutex_lock(&ctx->lock);
    ctx->pending--;
    if(ctx->pending <= 0) {
        ctx->pending = 0;
        waiter = ctx->waiter;
        ctx->waiter = 0;
    }
    pthread_mutex_unlock(&ctx->lock);

    if(waiter != 0)
        proc_wakeup_by((int32_t)waiter, VFSD_WAKE_TOKEN_CLONE_DUP);
}

/*
 * Waiting on driver-side FS_CMD_DUP completion. This wait runs in a vfsd
 * IPC worker context (do_vfs_proc_clone) with NO locks held. It sleep-polls
 * with backoff instead of a bare proc_block_by(): the sleep is timer-driven
 * so it always returns, while clone_dup_ctx_complete()'s proc_wakeup_by()
 * still interrupts it early on the fast path. It ends with whatever is
 * left of CLONE_DRIVER_WAIT_US, counted from since (the driver_clock() the
 * clone started with): the round trips the clone made before coming here
 * were paid out of the same budget.
 */
#define CLONE_DUP_WAIT_STEP_MIN_US 500U
#define CLONE_DUP_WAIT_STEP_MAX_US 5000U

/* must be called with NO _vfs_lock held (sleeps) */
void clone_dup_ctx_wait(clone_dup_ctx_t* ctx, uint64_t since) {
    /*
     * Wait for the driver-side FS_CMD_DUP of every job that counts on this
     * ctx: a child running ahead of them finds devices that do not know its
     * descriptors yet. Only jobs for the system's drivers count, and of those not
     * the ones queued on a lane that is already stalled (see
     * queue_driver_dup_job) - one silent driver must not put a second on
     * every fork in the system.
     */
    uint32_t slept = 0;
    uint32_t step = CLONE_DUP_WAIT_STEP_MIN_US;

    while(true) {
        uint32_t left = driver_budget_left(since, CLONE_DRIVER_WAIT_US);
        /* what was slept bounds the wait by itself, clock or no clock */
        if(slept >= CLONE_DRIVER_WAIT_US)
            left = 0;

        pthread_mutex_lock(&ctx->lock);
        int owed = ctx->pending;
        if(owed <= 0 || left == 0) {
            ctx->waiter = 0;
            pthread_mutex_unlock(&ctx->lock);
            uint32_t kept = 0;
            if(owed > 0 && driver_log_due(&kept))
                klog("vfsd: clone: %d driver dup(s) still queued, not waiting any longer (%u reports kept back)\n",
                        owed, kept);
            return;
        }
        ctx->waiter = pthread_self();
        pthread_mutex_unlock(&ctx->lock);
        uint32_t nap = (step > left) ? left : step;
        usleep(nap);
        slept += nap;
        step *= 2;
        if(step > CLONE_DUP_WAIT_STEP_MAX_US)
            step = CLONE_DUP_WAIT_STEP_MAX_US;
    }
}

/* ---- close ---- */

static bool driver_close_needed(const file_t* file) {
    uint32_t type = FS_BASE_TYPE(file->fsinfo.type);
    /*
     * Regular filesystem objects in rootfs do not keep per-fd runtime state in
     * the backing driver. Zombie cleanup already detached the VFS-side slot, so
     * round-tripping a no-op FS_CMD_CLOSE for every inherited script/config file
     * only lengthens the window where boot-time metadata traffic contends with
     * reaping detached helpers.
     */
    if(type == FS_TYPE_FILE || type == FS_TYPE_DIR || type == FS_TYPE_LINK)
        return false;
    return file->fsinfo.mount_pid > 0 && file->fsinfo.node != 0;
}

/*
 * Outbound FS_CMD_CLOSE from a handler's UNLOCKED phase: the dup2
 * pipe-victim path, which wants the -1 ahead of the paired FS_CMD_DUP. Never
 * call while _vfs_lock is held (see lock rules in vfsd.h). Non-zero when
 * the driver did not take it; the caller then leaves the close to the lane.
 */
int vfs_driver_close(int32_t pid, int32_t owner_pid, int32_t fd, file_t* file) {
    if(file == NULL || !driver_close_needed(file))
        return 0;

    proto_t in;
    int rc = IPC_ERROR_RETRY;
    if(driver_close_req(&in, pid, owner_pid, fd, file))
        rc = driver_sync_call(file->fsinfo.mount_pid, FS_CMD_CLOSE, &in,
                DRIVER_SYNC_BUDGET_US, true);
    PF->clear(&in);
    return rc;
}

/*
 * Takes the task over. May be called while holding _vfs_lock (write): only
 * touches the lanes.
 */
void enqueue_driver_close_task(driver_close_task_t* task) {
    pthread_t tid = 0;
    bool queued = false;
    bool complain = false;
    int32_t mount_pid;

    if(task == NULL)
        return;
    if(!driver_close_needed(&task->file)) {
        free(task);
        return;
    }

    task->job_type = DRIVER_ASYNC_JOB_CLOSE;
    mount_pid = task->file.fsinfo.mount_pid;
    pthread_mutex_lock(&_driver_async_worker.lock);
    driver_lane_t* lane = lane_get(mount_pid, true);
    if(lane != NULL && lane->jobs.num < LANE_JOBS_MAX) {
        jobq_push(&lane->jobs, task);
        tid = _driver_async_worker.thread;
        queued = true;
    }
    else if(lane == NULL || !lane->drop_logged) {
        if(lane != NULL)
            lane->drop_logged = 1;
        complain = true;
    }
    pthread_mutex_unlock(&_driver_async_worker.lock);

    if(!queued) {
        /* the driver took nothing for thousands of closes (or every lane is
         * backed up): its side of this descriptor is its own loss */
        if(complain)
            klog("vfsd: driver %d close backlog full, dropping\n", mount_pid);
        free(task);
        return;
    }
    driver_async_wake(tid);
}

/* ---- dup ---- */

/* does the driver behind this descriptor want to hear about a dup of it? */
static bool driver_dup_needed(int32_t mount_pid, const file_t* file) {
    if(file == NULL || file->node == NULL)
        return false;
    uint32_t type = FS_BASE_TYPE(file->fsinfo.type);
    /*
     * Regular filesystem objects do not carry per-fd runtime state in their
     * mount driver. Reads and writes always pass the current offset down from
     * libc, and the generic vdevice layer can lazily rebuild its cache from the
     * VFS node info on first access. Avoid synchronously round-tripping every
     * fork/dup of rootfs script files through the backing fs server so a stuck
     * FS_CMD_DUP cannot strand the parent and child in fork.
     */
    if(type == FS_TYPE_FILE || type == FS_TYPE_DIR || type == FS_TYPE_LINK)
        return false;
    return mount_pid > 0;
}

static int driver_dup_call(int32_t mount_pid, int32_t from_pid, int32_t from_fd,
        int32_t dup_pid, int32_t dup_fd, const file_t* file,
        uint32_t max_wait_us, bool probe) {
    proto_t in;
    int rc = IPC_ERROR_RETRY;
    if(driver_dup_req(&in, from_pid, from_fd, dup_pid, dup_fd, file))
        rc = driver_sync_call(mount_pid, FS_CMD_DUP, &in, max_wait_us, probe);
    PF->clear(&in);
    return rc;
}

/*
 * Outbound FS_CMD_DUP from a handler's UNLOCKED phase, for the requester's
 * own dup/dup2 of a pipe end: never while _vfs_lock is held.
 */
int vfs_driver_dup_now(int32_t mount_pid, int32_t from_pid, int32_t from_fd,
        int32_t dup_pid, int32_t dup_fd, const file_t* file) {
    if(!driver_dup_needed(mount_pid, file))
        return 0;

    /*
     * Whether a same-process dup still needs this round trip is decided by
     * the caller (vfs_driver_dup): most devices let the device-side cache
     * lazily clone from the surviving source fd on first access, but piped
     * counts descriptors and must see every dup. Cross-process fork/clone
     * always ships: the parent is free to close the source fd before the
     * child performs its first device I/O, and anonymous device nodes (for
     * example accepted netd sockets) keep their live per-fd runtime object
     * behind fsinfo.data — a lazy first-access clone would let the parent's
     * early close reap that runtime object before the child-side cache
     * exists.
     *
     * The driver's reply is not waited for, only its taking the request,
     * and that for one budget at most: a stalled driver costs the caller
     * this dup, never the thread.
     */
    return driver_dup_call(mount_pid, from_pid, from_fd, dup_pid, dup_fd, file,
            DRIVER_SYNC_BUDGET_US, true);
}

/* is something of this driver's queued, or on its way, ahead of a new offer? */
static bool lane_busy(int32_t pid) {
    bool busy = false;
    pthread_mutex_lock(&_driver_async_worker.lock);
    driver_lane_t* lane = lane_get(pid, false);
    if(lane != NULL)
        busy = (lane->jobs.num > 0 || lane->sending != 0);
    pthread_mutex_unlock(&_driver_async_worker.lock);
    return busy;
}

/*
 * FS_CMD_DUP for a descriptor a new process inherits, from the UNLOCKED
 * phase of VFS_PROC_CLONE. core is waiting for that handler and every fork
 * and exit in the system is waiting for core, so:
 *  - the system's driver gets a round trip like any other, but out of what is
 *    left of the budget the whole clone has (since: the driver_clock() it
 *    started with), and never as the probe of a driver known stalled: the
 *    clone after the one that found a driver silent pays nothing for it;
 *  - anybody else's gets one offer, and only when nothing of that driver's
 *    is queued ahead of it (its lane keeps closes and dups in order).
 * IPC_ERROR_RETRY: not taken now. The caller may leave it to the lane.
 */
int vfs_driver_dup_clone(int32_t mount_pid, int32_t from_pid, int32_t from_fd,
        int32_t dup_pid, int32_t dup_fd, const file_t* file, uint64_t since) {
    if(!driver_dup_needed(mount_pid, file))
        return 0;
    if(!driver_trusted(mount_pid) && lane_busy(mount_pid))
        return IPC_ERROR_RETRY;
    return driver_dup_call(mount_pid, from_pid, from_fd, dup_pid, dup_fd, file,
            driver_budget_left(since, CLONE_DRIVER_WAIT_US), false);
}

/* runs on the dispatcher thread, takes _vfs_lock itself */
static bool driver_dup_job_still_valid(const driver_dup_job_t* job) {
    file_t* current;
    bool valid = false;

    if(job == NULL)
        return false;
    if(job->dup_pid < 0 || job->dup_pid >= (int32_t)_max_proc_table_num)
        return false;
    if(job->dup_fd < 0 || job->dup_fd >= MAX_OPEN_FILE_PER_PROC)
        return false;

    pthread_rwlock_rdlock(&_vfs_lock);
    do {
        if(_proc_fds_table[job->dup_pid].state != RUNNING)
            break;
        if(_proc_fds_table[job->dup_pid].uuid != job->dup_uuid)
            break;
        if(_proc_fds_table[job->dup_pid].fds == NULL)
            break; /* fd array gone (slot reaped): nothing to dup onto */

        current = &_proc_fds_table[job->dup_pid].fds[job->dup_fd];
        if(current->node == NULL)
            break;
        if(current->node != job->file.node)
            break;
        if(current->fsinfo.node != job->file.fsinfo.node)
            break;
        if(current->fsinfo.mount_pid != job->file.fsinfo.mount_pid)
            break;
        if(current->fsinfo.data != job->file.fsinfo.data)
            break;
        valid = true;
    } while(0);
    pthread_rwlock_unlock(&_vfs_lock);
    return valid;
}

/* may be called while holding _vfs_lock (write): only touches ctx and lanes */
bool queue_driver_dup_job(clone_dup_ctx_t* ctx, int32_t mount_pid,
        int32_t from_pid, int32_t from_fd,
        int32_t dup_pid, int32_t dup_fd, file_t* file) {
    uint32_t type;
    driver_dup_job_t* job;
    pthread_t tid;

    if(file == NULL || file->node == NULL || mount_pid <= 0)
        return false;
    type = FS_BASE_TYPE(file->fsinfo.type);
    if(type == FS_TYPE_FILE || type == FS_TYPE_DIR || type == FS_TYPE_LINK)
        return false;
    if(from_pid == dup_pid)
        return false;
    if(_driver_async_worker.started == 0)
        return false;

    job = (driver_dup_job_t*)calloc(1, sizeof(driver_dup_job_t));
    if(job == NULL)
        return false;

    job->job_type = DRIVER_ASYNC_JOB_DUP;
    job->mount_pid = mount_pid;
    job->from_pid = from_pid;
    job->from_fd = from_fd;
    job->dup_pid = dup_pid;
    job->dup_fd = dup_fd;
    job->dup_uuid = _proc_fds_table[dup_pid].uuid;
    job->file = *file;

    pthread_mutex_lock(&_driver_async_worker.lock);
    driver_lane_t* lane = lane_get(mount_pid, true);
    if(lane == NULL || lane->jobs.num >= LANE_JOBS_MAX) {
        pthread_mutex_unlock(&_driver_async_worker.lock);
        free(job);
        return false;
    }
    /*
     * A lane its driver has been turning away for a while still gets the
     * job - the dup lands whenever the driver comes back, if the fd is
     * still there - but the clone does not wait for it.
     */
    if(ctx != NULL && lane->stall < LANE_STALL_US) {
        pthread_mutex_lock(&ctx->lock);
        ctx->pending++;
        pthread_mutex_unlock(&ctx->lock);
        clone_dup_ctx_ref(ctx); /* released by whoever completes the job */
        job->ctx = ctx;
    }
    jobq_push(&lane->jobs, job);
    tid = _driver_async_worker.thread;
    pthread_mutex_unlock(&_driver_async_worker.lock);
    driver_async_wake(tid);
    return true;
}

/*
 * Notify the mount driver of a same-process dup/dup2 (VFS_DUP/VFS_DUP2
 * handlers). Must be called with NO _vfs_lock held.
 *
 * Only pipes need this: piped refcounts descriptors to derive reader/writer
 * closed, and a dup'd pipe end routinely outlives its source fd (shell
 * pipelines do dup2(pipe,0/1) then close the original). Every other device
 * keeps the lazy first-access clone design — no round trip here.
 *
 * The round trip is synchronous by design and must stay that way: piped's
 * refcount only stays consistent if the +1 lands before the caller can
 * issue any further close on this pipe (libc sends FS_CMD_CLOSE directly
 * from user space, bypassing every vfsd queue). Returns non-zero if the
 * driver never got the +1; the caller then drops driver_ref on the new fd
 * so exit cleanup does not ship an unmatched CLOSE.
 */
int vfs_driver_dup(int32_t from_pid, int32_t from_fd,
        int32_t dup_pid, int32_t dup_fd, file_t* file) {
    if(file == NULL || file->node == NULL)
        return 0;
    if(!FS_IS_TYPE(file->fsinfo.type, FS_TYPE_PIPE))
        return 0;
    if(file->fsinfo.mount_pid <= 0)
        return 0;
    return vfs_driver_dup_now(file->fsinfo.mount_pid, from_pid, from_fd,
            dup_pid, dup_fd, file);
}

/* ---- dispatcher ---- */

static void free_driver_kids_job(driver_kids_job_t* job) {
    if(job == NULL)
        return;
    if(job->infos != NULL)
        free(job->infos);
    free(job);
}

static void kids_publish(driver_kids_job_t* job) {
    pthread_mutex_lock(&_kids_results_lock);
    jobq_push(&_kids_results, job);
    pthread_mutex_unlock(&_kids_results_lock);
}

/*
 * Offer one close/dup job to its driver without waiting. 0: the driver has
 * it; 1: nobody wants it any more; IPC_ERROR_RETRY: not now; any other
 * negative: this driver cannot take it (gone, no ipc, refused).
 */
static int driver_job_send(int32_t pid, driver_job_t* job) {
    proto_t in;
    bool whole;
    int cmd;

    if(job->job_type == DRIVER_ASYNC_JOB_CLOSE) {
        driver_close_task_t* task = (driver_close_task_t*)job;
        cmd = FS_CMD_CLOSE;
        whole = driver_close_req(&in, task->pid, task->owner_pid, task->fd, &task->file);
    }
    else if(job->job_type == DRIVER_ASYNC_JOB_DUP) {
        driver_dup_job_t* dup = (driver_dup_job_t*)job;
        if(!driver_dup_job_still_valid(dup))
            return 1;
        cmd = FS_CMD_DUP;
        whole = driver_dup_req(&in, dup->from_pid, dup->from_fd,
                dup->dup_pid, dup->dup_fd, &dup->file);
    }
    else {
        return IPC_ERROR_NO_READY;
    }

    /* no memory for the request right now: same as the driver saying later */
    int rc = whole ? ipc_call_try(pid, cmd, &in, false) : IPC_ERROR_RETRY;
    PF->clear(&in);
    return rc < 0 ? rc : 0;
}

/* a job leaves the lanes for good: rc < 0 when its driver never got it */
static void driver_job_done(driver_job_t* job, int rc) {
    if(job->job_type == DRIVER_ASYNC_JOB_DUP) {
        driver_dup_job_t* dup = (driver_dup_job_t*)job;
        uint32_t kept = 0;
        if(rc < 0 && driver_log_due(&kept)) {
            klog("vfsd: driver dup failed mount=%d from=%d:%d dup=%d:%d node=%u (%u reports kept back)\n",
                    dup->mount_pid, dup->from_pid, dup->from_fd,
                    dup->dup_pid, dup->dup_fd, dup->file.fsinfo.node, kept);
        }
        if(dup->ctx != NULL) {
            clone_dup_ctx_complete(dup->ctx);
            clone_dup_ctx_unref(dup->ctx);
        }
        free(dup);
    }
    else if(job->job_type == DRIVER_ASYNC_JOB_KIDS) {
        /* only a listing nobody fetched ends up here: publish the failure
         * so the directory stops showing as loading */
        driver_kids_job_t* kids = (driver_kids_job_t*)job;
        kids->res = -1;
        kids_publish(kids);
    }
    else {
        free(job);
    }
}

static void lane_service(driver_lane_t* lane) {
    for(int n = 0; n < LANE_BURST; n++) {
        driver_job_t* job = NULL;
        int32_t pid;

        /*
         * The job is taken OFF the lane for the offer and put back at the
         * head when refused: whoever empties the lane meanwhile (the driver
         * exited) must not find a job this thread is in the middle of, and
         * says so through lane->sending - a refused job then has nobody
         * left to go back to.
         */
        pthread_mutex_lock(&_driver_async_worker.lock);
        pid = lane->pid;
        if(pid != 0 && lane->wait == 0)
            job = (driver_job_t*)jobq_pop(&lane->jobs);
        if(job != NULL)
            lane->sending = 1;
        pthread_mutex_unlock(&_driver_async_worker.lock);
        if(job == NULL)
            return;

        int rc = driver_job_send(pid, job);

        pthread_mutex_lock(&_driver_async_worker.lock);
        if(lane->sending == 2 && rc == IPC_ERROR_RETRY)
            rc = IPC_ERROR_NO_READY;
        lane->sending = 0;
        if(rc == IPC_ERROR_RETRY) {
            jobq_push_head(&lane->jobs, job);
            lane_refused(lane);
            pthread_mutex_unlock(&_driver_async_worker.lock);
            return;
        }
        if(rc != 1) {
            /* the driver answered for this lane, one way or the other */
            lane->tries = 0;
            lane->step = 0;
            lane->wait = 0;
            lane->stall = 0;
            lane->drop_logged = 0;
        }
        pthread_mutex_unlock(&_driver_async_worker.lock);
        driver_job_done(job, rc == 1 ? 0 : rc);
    }
}

static void* driver_kids_thread_entry(void* arg);

/*
 * The dispatcher's look at everything, taken in ONE locked pass with
 * nothing that can sleep between it and the block that follows: a wakeup
 * for a job queued after this pass is still latched when the block is
 * entered, one for a job queued before it is not needed.
 * Returns 0 when there is something to do right away, UINT32_MAX when
 * there is nothing at all, else how long (usec) until the first lane that
 * is backing off wants its next offer.
 */
static uint32_t dispatch_plan(void) {
    driver_lane_t* spawn[DRIVER_KIDS_THREADS_MAX];
    uint32_t spawn_num = 0;
    jobq_t refused = {NULL, NULL, 0};
    uint32_t wait = UINT32_MAX;
    bool run = false;
    driver_job_t* job;

    pthread_mutex_lock(&_driver_async_worker.lock);
    if(_orphans.num > 0)
        run = true;
    for(int i = 0; i < DRIVER_LANE_MAX; i++) {
        driver_lane_t* lane = &_lanes[i];
        if(lane->pid == 0)
            continue;

        if(lane->kids.num > 0 && !lane->kids_active) {
            /*
             * Threads are what a driver that never answers a listing costs,
             * for a whole fetch budget each. The system's drivers that already
             * stalled share DRIVER_KIDS_PROBES_MAX of them and everybody
             * else's drivers DRIVER_KIDS_GUESTS_MAX, so neither kind can
             * hold the threads the system's own file systems list with.
             */
            bool stalled = health_kids_stalled(lane->pid);
            bool guest = !driver_trusted(lane->pid);
            bool probe = stalled && !guest;
            bool taken = guest ? (_kids_guests >= DRIVER_KIDS_GUESTS_MAX) :
                    (probe && _kids_probes >= DRIVER_KIDS_PROBES_MAX);
            if(taken && stalled) {
                /* enough threads are finding out about stalled drivers */
                jobq_move(&refused, &lane->kids);
            }
            else if(taken || _kids_threads >= DRIVER_KIDS_THREADS_MAX) {
                if(wait > LANE_STEP_MAX_US)
                    wait = LANE_STEP_MAX_US; /* look again when one may be back */
            }
            else {
                lane->kids_active = 1;
                lane->kids_probe = probe ? 1 : 0;
                lane->kids_guest = guest ? 1 : 0;
                _kids_threads++;
                if(probe)
                    _kids_probes++;
                if(guest)
                    _kids_guests++;
                spawn[spawn_num++] = lane;
            }
        }

        if(lane->jobs.num > 0) {
            if(lane->wait == 0)
                run = true;
            else if(lane->wait < wait)
                wait = lane->wait;
        }
        else if(lane->kids.num == 0 && !lane->kids_active) {
            memset(lane, 0, sizeof(driver_lane_t)); /* nothing left for this driver */
        }
    }
    pthread_mutex_unlock(&_driver_async_worker.lock);

    for(uint32_t i = 0; i < spawn_num; i++) {
        pthread_t tid;
        if(pthread_create(&tid, NULL, driver_kids_thread_entry, spawn[i]) == 0) {
            pthread_detach(tid);
            continue;
        }
        pthread_mutex_lock(&_driver_async_worker.lock);
        kids_thread_gone_locked(spawn[i]);
        jobq_move(&refused, &spawn[i]->kids);
        pthread_mutex_unlock(&_driver_async_worker.lock);
    }

    /*
     * Refused listings may have left their lanes empty (one more pass frees
     * them), and starting a thread may have slept: the pass above is no
     * longer the last thing before the block, so take another.
     */
    if(refused.num > 0 || spawn_num > 0)
        run = true;
    while((job = (driver_job_t*)jobq_pop(&refused)) != NULL)
        driver_job_done(job, IPC_ERROR_NO_READY);

    return run ? 0 : wait;
}

static void* driver_async_worker_entry(void* arg) {
    driver_async_worker_t* worker = (driver_async_worker_t*)arg;

    pthread_mutex_lock(&worker->lock);
    worker->thread = pthread_self();
    pthread_mutex_unlock(&worker->lock);

    while(true) {
        jobq_t gone = {NULL, NULL, 0};
        driver_job_t* job;

        pthread_mutex_lock(&worker->lock);
        jobq_move(&gone, &_orphans);
        pthread_mutex_unlock(&worker->lock);
        while((job = (driver_job_t*)jobq_pop(&gone)) != NULL)
            driver_job_done(job, IPC_ERROR_NO_READY);

        for(int i = 0; i < DRIVER_LANE_MAX; i++)
            lane_service(&_lanes[i]);

        uint32_t wait = dispatch_plan();
        if(wait == 0) {
            /* more to send, or a lane on its first retries: let whoever is
             * serving the last job have this core first */
            syscall0(SYS_YIELD);
            continue;
        }
        if(wait == UINT32_MAX) {
            proc_block_by(VFSD_WAKE_TOKEN_DRIVER_ASYNC);
            continue;
        }

        /*
         * Only lanes that are backing off are left. A new job (or any other
         * wake edge) cuts the block short, so the lanes are charged what
         * really went by on the kernel clock, not the nominal wait: a
         * refusing driver is not offered its job again just because other
         * lanes are busy. The clock moves in ticks; a block too short to
         * show on it charges nothing and is simply taken again.
         */
        uint64_t t0 = 0, t1 = 0;
        bool timed = (kernel_tic(NULL, &t0) == 0);
        proc_block_timeout(VFSD_WAKE_TOKEN_DRIVER_ASYNC, wait);
        if(timed && kernel_tic(NULL, &t1) == 0 && t1 >= t0 && (t1 - t0) < wait)
            wait = (uint32_t)(t1 - t0);
        if(wait == 0)
            continue;
        pthread_mutex_lock(&worker->lock);
        for(int i = 0; i < DRIVER_LANE_MAX; i++) {
            if(_lanes[i].wait > wait)
                _lanes[i].wait -= wait;
            else
                _lanes[i].wait = 0;
        }
        pthread_mutex_unlock(&worker->lock);
    }

    return NULL;
}

void start_driver_async_worker(void) {
    pthread_t tid;

    pthread_mutex_lock(&_driver_async_worker.lock);
    if(_driver_async_worker.started == 0) {
        if(pthread_create(&tid, NULL, driver_async_worker_entry, &_driver_async_worker) == 0) {
            pthread_detach(tid);
            _driver_async_worker.thread = tid;
            _driver_async_worker.started = 1;
        }
    }
    pthread_mutex_unlock(&_driver_async_worker.lock);
}

/*
 * The process behind pid is gone (called from clear_zombie, _vfs_lock held
 * for writing): whatever was still queued for it as a driver has nobody to
 * go to, and must not reach a later process that gets the same pid. The
 * dispatcher finishes the jobs off; nothing here calls out or sleeps.
 */
void driver_async_forget_pid(int32_t pid) {
    pthread_t tid = 0;

    if(pid <= 0)
        return;
    pthread_mutex_lock(&_driver_async_worker.lock);
    driver_lane_t* lane = lane_get(pid, false);
    if(lane != NULL) {
        if(lane->sending != 0)
            lane->sending = 2;
        if(lane->jobs.num > 0 || lane->kids.num > 0) {
            jobq_move(&_orphans, &lane->jobs);
            jobq_move(&_orphans, &lane->kids);
            tid = _driver_async_worker.thread;
        }
    }
    pthread_mutex_unlock(&_driver_async_worker.lock);
    health_forget(pid);
    driver_async_wake(tid);
}

/* ---- directory kids lazy loading ---- */

/* caller must hold _vfs_lock (read or write) */
static inline bool vfs_node_kids_loaded(vfs_node_t* node) {
    if(node == NULL || !FS_IS_TYPE(node->fsinfo.type, FS_TYPE_DIR))
        return true;
    return (node->fsinfo.state & FS_STATE_KIDS_LOADED) != 0;
}

/* caller must hold _vfs_lock (write) */
static inline void vfs_set_kids_loaded(vfs_node_t* node) {
    if(node != NULL && FS_IS_TYPE(node->fsinfo.type, FS_TYPE_DIR))
        node->fsinfo.state |= FS_STATE_KIDS_LOADED;
}

/* caller must hold _vfs_lock (write) */
static int32_t vfs_commit_kids_to_node(vfs_node_t* father, const fsinfo_t* infos, uint32_t num) {
    if(father == NULL || !FS_IS_TYPE(father->fsinfo.type, FS_TYPE_DIR))
        return -1;

    for(uint32_t i = 0; i < num; i++) {
        fsinfo_t info;
        vfs_node_t* node;

        /* the mount driver is just another process: terminate its name
         * before the strcmp in vfs_find_kid_raw and before storing it */
        memcpy(&info, &infos[i], sizeof(fsinfo_t));
        vfsd_fsinfo_terminate(&info);

        if(vfs_find_kid_raw(father, info.name) != NULL)
            continue;

        node = vfsd_new_node();
        if(node == NULL)
            continue;

        info.node = vfs_get_node_id(node);
        info.mount_pid = -1;
        memcpy(&node->fsinfo, &info, sizeof(fsinfo_t));
        vfs_add_node(0, father, node);
    }
    return 0;
}

/* takes _vfs_lock itself: is somebody still going to use this listing? */
static bool kids_job_wanted(const driver_kids_job_t* job) {
    bool wanted;

    pthread_rwlock_rdlock(&_vfs_lock);
    vfs_node_t* father = vfs_get_node_by_id(job->father_node_id);
    wanted = (father != NULL &&
            FS_IS_TYPE(father->fsinfo.type, FS_TYPE_DIR) &&
            get_mount_pid(father) == job->mount_pid);
    pthread_rwlock_unlock(&_vfs_lock);
    return wanted;
}

/*
 * How long one listing may take, refusals and the driver's work together.
 * The requesters gave up long before (KIDS_LOAD_WAIT_BUDGET_US); this is
 * what the lane's thread spends before the driver is written off as
 * stalled and the thread goes home.
 */
#define KIDS_FETCH_BUDGET_US 10000000U
/* a driver that is not the system's holds one of DRIVER_KIDS_GUESTS_MAX threads
 * meanwhile: no longer than its requesters wait (KIDS_LOAD_WAIT_BUDGET_US) */
#define KIDS_FETCH_GUEST_BUDGET_US 2000000U

#define KIDS_FETCH_OK        0
#define KIDS_FETCH_TIMEOUT   IPC_ERROR_RETRY     /* budget spent: driver stalled */
#define KIDS_FETCH_ABANDONED IPC_ERROR_SELF      /* dropped with the request still out */
#define KIDS_FETCH_FAILED    IPC_ERROR_NO_READY  /* no listing, nothing left out */

/* A small listing fits a packet reply. Large listings explicitly ask for
 * the original unbounded payload format. Charge both attempts to one budget. */
#define KIDS_LEGACY 1
static int packet_kids(driver_kids_job_t* job, uint32_t* budget) {
    ipc_service_t s;
    uint64_t start = driver_clock();
    if(!start || !*budget || !driver_trusted(job->mount_pid) ||
            ipc_router_service(job->mount_pid, job->mount_pid, &s) ||
            !(s.features & IPC_IO_KIDS))
        return KIDS_LEGACY;
    ipc_io_header_t h = {.info = job->father_info};
    ipc_packet_t pkt = {.env.msg.opcode = IPC_IO_KIDS,
        .length = sizeof(h), .deadline = start + *budget};
    memcpy(pkt.data, &h, sizeof(h));
    int rc = ipc_packet_submit(s.conn, &pkt);
    if(rc) {
        *budget = driver_budget_left(start, *budget);
        return *budget ? KIDS_LEGACY : KIDS_FETCH_TIMEOUT;
    }
    ipc_waitset_t set = {.count = 1, .tickets = {pkt.env.reply}};
    for(;;) {
        uint32_t left = driver_budget_left(start, *budget);
        if(!left || !kids_job_wanted(job)) {
            if(ipc_cancel(pkt.env.reply) == IPC_MSG_BUSY)
                ipc_packet_wait(&pkt);
            return left ? KIDS_FETCH_ABANDONED : KIDS_FETCH_TIMEOUT;
        }
        set.deadline = start + *budget - left + (left < 10000 ? left : 10000);
        rc = ipc_wait_any(&set);
        if(rc == IPC_MSG_TIMEOUT)
            continue;
        if(rc < 0) {
            if(ipc_cancel(pkt.env.reply) == IPC_MSG_BUSY)
                ipc_packet_wait(&pkt);
            return KIDS_FETCH_FAILED;
        }
        break;
    }
    rc = ipc_packet_wait(&pkt);
    if(rc)
        return rc == IPC_MSG_TIMEOUT ? KIDS_FETCH_TIMEOUT : KIDS_FETCH_FAILED;
    if(pkt.result == IPC_IO_OVERFLOW) {
        *budget = driver_budget_left(start, *budget);
        return *budget ? KIDS_LEGACY : KIDS_FETCH_TIMEOUT;
    }
    if(pkt.result < 0 || (uint32_t)pkt.result > IPC_INLINE_MAX / sizeof(fsinfo_t) ||
            pkt.length != sizeof(fsinfo_t) * (uint32_t)pkt.result)
        return KIDS_FETCH_FAILED;
    if(pkt.length) {
        job->infos = malloc(pkt.length);
        if(!job->infos)
            return KIDS_FETCH_FAILED;
        memcpy(job->infos, pkt.data, pkt.length);
    }
    job->num = pkt.result;
    return KIDS_FETCH_OK;
}

/*
 * Runs on a lane's kids thread ONLY, with no lock held. The request carries
 * IPC_NO_WAIT and the reply is polled for, so the thread is never parked on
 * the driver. A request given up on stays out at the driver and this
 * thread's next call to it would be held behind it, which is why TIMEOUT
 * and ABANDONED both end the thread.
 */
static int32_t vfs_fetch_kids_from_driver(driver_kids_job_t* job, uint32_t budget_us) {
    proto_t in, out;
    ipc_poll_t poll = {0, 0};
    uint32_t waited = 0;
    int ipc_id;

    job->num = 0;
    job->infos = NULL;
    if(job->mount_pid <= 0)
        return KIDS_FETCH_FAILED;

    int packet_rc = packet_kids(job, &budget_us);
    if(packet_rc != KIDS_LEGACY)
        return packet_rc;
    PF->init(&in)->addi(&in, (int32_t)job->father_info.node)->
        add(&in, &job->father_info, sizeof(fsinfo_t));
    if(!driver_req_whole(&in, 1)) {
        PF->clear(&in);
        return KIDS_FETCH_FAILED;
    }

    while(true) {
        ipc_id = ipc_call_try(job->mount_pid, FS_CMD_KIDS, &in, true);
        if(ipc_id >= 0)
            break;
        if(ipc_id != IPC_ERROR_RETRY) {
            PF->clear(&in);
            return KIDS_FETCH_FAILED;
        }
        if(waited >= budget_us) {
            PF->clear(&in);
            return KIDS_FETCH_TIMEOUT;
        }
        uint32_t slept = ipc_poll_pause(&poll);
        waited += slept;
        /* the directory went away (umount, driver exit) while we slept */
        if(slept != 0 && !kids_job_wanted(job)) {
            PF->clear(&in);
            return KIDS_FETCH_FAILED;
        }
    }
    PF->clear(&in);

    PF->init(&out);
    poll.tries = 0;
    poll.step = 0;
    while(true) {
        int res = ipc_reply_try(job->mount_pid, ipc_id, &out);
        if(res == 0)
            break;
        if(res != IPC_ERROR_RETRY) {
            PF->clear(&out);
            return KIDS_FETCH_FAILED;
        }
        if(waited >= budget_us) {
            PF->clear(&out);
            return KIDS_FETCH_TIMEOUT;
        }
        uint32_t slept = ipc_poll_pause(&poll);
        waited += slept;
        if(slept != 0 && !kids_job_wanted(job)) {
            PF->clear(&out);
            return KIDS_FETCH_ABANDONED;
        }
    }

    /*
     * Reply: int32 num followed by num fsinfo_t. A negative num is the
     * driver's failure report (vdevice do_kids: -1, errno) - never cache
     * that as an empty directory; the next access retries the driver.
     */
    int32_t count = proto_read_int(&out);
    if(count < 0) {
        PF->clear(&out);
        return KIDS_FETCH_FAILED;
    }
    job->num = (uint32_t)count;
    if(job->num > 0) {
        int32_t sz = 0;
        fsinfo_t* src = (fsinfo_t*)proto_read(&out, &sz);
        if(src == NULL || sz < 0 ||
                (uint64_t)sz < sizeof(fsinfo_t) * (uint64_t)job->num) {
            job->num = 0;
            PF->clear(&out);
            return KIDS_FETCH_FAILED;
        }

        job->infos = (fsinfo_t*)malloc(sizeof(fsinfo_t) * job->num);
        if(job->infos == NULL) {
            job->num = 0;
            PF->clear(&out);
            return KIDS_FETCH_FAILED;
        }
        memcpy(job->infos, src, sizeof(fsinfo_t) * job->num);
    }

    PF->clear(&out);
    return KIDS_FETCH_OK;
}

/*
 * A lane's kids thread: fetches the lane's listings one after the other and
 * goes away when there are none left, or when the driver stalls on one. It
 * lives for one burst of listings (directories are fetched once and then
 * cached), so most of the time no driver has one.
 */
static void* driver_kids_thread_entry(void* arg) {
    driver_lane_t* lane = (driver_lane_t*)arg;
    driver_async_worker_t* worker = &_driver_async_worker;
    jobq_t dropped = {NULL, NULL, 0};
    driver_job_t* it;
    pthread_t tid;

    pthread_mutex_lock(&worker->lock);
    uint32_t budget = lane->kids_guest ? KIDS_FETCH_GUEST_BUDGET_US : KIDS_FETCH_BUDGET_US;
    while(true) {
        driver_kids_job_t* job = (driver_kids_job_t*)jobq_pop(&lane->kids);
        if(job == NULL)
            break;
        /* stamped under the lock that popped the job: there is no window in
         * which the directory is neither queued nor marked in flight */
        lane->kids_inflight = job->father_node_id;
        pthread_mutex_unlock(&worker->lock);

        int32_t rc = vfs_fetch_kids_from_driver(job, budget);
        job->res = (rc == KIDS_FETCH_OK) ? 0 : -1;
        if(rc == KIDS_FETCH_OK)
            health_kids_set(job->mount_pid, false);
        else if(rc == KIDS_FETCH_TIMEOUT)
            health_kids_set(job->mount_pid, true);

        /* drop the in-flight mark BEFORE publishing the result: a requester
         * that sees the mark is guaranteed a result still to come, one that
         * misses it at worst queues a harmless duplicate */
        pthread_mutex_lock(&worker->lock);
        lane->kids_inflight = 0;
        if(rc == KIDS_FETCH_TIMEOUT)
            jobq_move(&dropped, &lane->kids); /* they would only time out too */
        pthread_mutex_unlock(&worker->lock);

        kids_publish(job);

        pthread_mutex_lock(&worker->lock);
        if(rc == KIDS_FETCH_TIMEOUT || rc == KIDS_FETCH_ABANDONED)
            break;
    }
    /* still under the lock that found the lane empty: a listing queued from
     * here on sees no thread attached and asks the dispatcher for one */
    kids_thread_gone_locked(lane);
    tid = worker->thread;
    pthread_mutex_unlock(&worker->lock);

    while((it = (driver_job_t*)jobq_pop(&dropped)) != NULL)
        driver_job_done(it, IPC_ERROR_RETRY);
    driver_async_wake(tid); /* the lane may be free to go, or want a new thread */
    return NULL;
}

/* caller must hold _vfs_lock (write) */
static void vfs_apply_driver_kids_job_locked(driver_kids_job_t* job) {
    vfs_node_t* father;

    if(job == NULL)
        return;
    father = vfs_get_node_by_id(job->father_node_id);
    if(father == NULL)
        return;

    father->kids_loading = 0;
    if(job->res != 0)
        return;
    if(!FS_IS_TYPE(father->fsinfo.type, FS_TYPE_DIR))
        return;
    if(get_mount_pid(father) != job->mount_pid)
        return;

    (void)vfs_commit_kids_to_node(father, job->infos, job->num);
    vfs_set_kids_loaded(father);
}

/*
 * Must be called with NO _vfs_lock held: applying a result takes the lock
 * itself, and callers may loop here while other workers hold it.
 */
void vfs_drain_driver_kids_results(void) {
    while(true) {
        driver_kids_job_t* job;

        pthread_mutex_lock(&_kids_results_lock);
        job = (driver_kids_job_t*)jobq_pop(&_kids_results);
        pthread_mutex_unlock(&_kids_results_lock);
        if(job == NULL)
            break;

        pthread_rwlock_wrlock(&_vfs_lock);
        vfs_apply_driver_kids_job_locked(job);
        pthread_rwlock_unlock(&_vfs_lock);
        free_driver_kids_job(job);
    }
}

/*
 * caller must hold _driver_async_worker.lock. A requester that gave up
 * after KIDS_LOAD_WAIT_BUDGET_US clears kids_loading; without this check
 * the next access would queue a second fetch of the same directory behind
 * the one still out at a slow driver, and so on.
 */
static bool kids_job_pending_locked(driver_lane_t* lane, uint32_t father_node_id) {
    if(lane->kids_inflight == father_node_id)
        return true;
    for(driver_job_t* it = lane->kids.head; it != NULL; it = it->next) {
        if(((driver_kids_job_t*)it)->father_node_id == father_node_id)
            return true;
    }
    return false;
}

/* caller must hold _vfs_lock (write) - it stamps father->kids_loading */
static bool queue_driver_kids_job(vfs_node_t* father, int32_t mount_pid) {
    driver_kids_job_t* job;
    pthread_t tid = 0;

    if(father == NULL || mount_pid <= 0)
        return false;
    if(_driver_async_worker.started == 0)
        return false;
    job = (driver_kids_job_t*)calloc(1, sizeof(driver_kids_job_t));
    if(job == NULL)
        return false;

    job->job_type = DRIVER_ASYNC_JOB_KIDS;
    job->mount_pid = mount_pid;
    job->father_node_id = vfs_get_node_id(father);
    vfs_fill_node_fsinfo(father, &job->father_info);

    pthread_mutex_lock(&_driver_async_worker.lock);
    driver_lane_t* lane = lane_get(mount_pid, true);
    if(lane != NULL && kids_job_pending_locked(lane, job->father_node_id)) {
        /* ride on the job already queued/in flight: its result clears
         * kids_loading for this directory exactly like ours would */
        pthread_mutex_unlock(&_driver_async_worker.lock);
        free(job);
        father->kids_loading = 1;
        return true;
    }
    if(lane == NULL || lane->kids.num >= LANE_KIDS_MAX) {
        pthread_mutex_unlock(&_driver_async_worker.lock);
        free(job);
        return false;
    }
    jobq_push(&lane->kids, job);
    /* an attached thread comes back for it by itself; otherwise the
     * dispatcher has to start one (not here: _vfs_lock is held) */
    if(!lane->kids_active)
        tid = _driver_async_worker.thread;
    pthread_mutex_unlock(&_driver_async_worker.lock);
    driver_async_wake(tid);

    father->kids_loading = 1;
    return true;
}

#define KIDS_LOAD_WAIT_BUDGET_US   2000000U
#define KIDS_LOAD_WAIT_STEP_MIN_US 500U
#define KIDS_LOAD_WAIT_STEP_MAX_US 5000U
/*
 * Handler threads that may sit waiting for listings at the same time, of
 * the 64 tasks vfsd has in all: past this a request finds its directory
 * not loaded yet instead of joining the wait.
 */
#define KIDS_LOAD_WAITERS_MAX      16
/* ... and a few more, apart from those, for listings of drivers that are
 * not the system's: they cannot use up the places above */
#define KIDS_LOAD_GUEST_WAITERS_MAX 4

static int32_t _kids_waiters = 0;
static int32_t _kids_guest_waiters = 0;

/*
 * Make sure a directory's kid list is loaded from its mount driver.
 * Called with NO _vfs_lock held: the wait below sleeps and the result
 * drain takes the lock itself. The node is re-validated by id after every
 * unlock, so a concurrent umount/del of the directory only ends the load
 * early, never dereferences a freed node.
 */
void vfs_ensure_kids_loaded(uint32_t node_id) {
    uint32_t waited = 0;
    uint32_t step = KIDS_LOAD_WAIT_STEP_MIN_US;
    int32_t* counted = NULL; /* the waiters count this thread is in */

    if(node_id == 0)
        return;

    while(true) {
        bool loading = false;

        pthread_rwlock_wrlock(&_vfs_lock);
        vfs_node_t* father = vfs_get_node_by_id(node_id);
        if(father == NULL || vfs_node_kids_loaded(father)) {
            pthread_rwlock_unlock(&_vfs_lock);
            break;
        }

        int32_t mount_pid = get_mount_pid(father);
        if(mount_pid <= 0) {
            vfs_set_kids_loaded(father);
            father->kids_loading = 0;
            pthread_rwlock_unlock(&_vfs_lock);
            break;
        }

        if(!father->kids_loading) {
            if(!queue_driver_kids_job(father, mount_pid)) {
                /* no lane or no memory: leave unloaded, next access retries */
                pthread_rwlock_unlock(&_vfs_lock);
                break;
            }
        }
        loading = (father->kids_loading != 0);
        pthread_rwlock_unlock(&_vfs_lock);
        if(!loading)
            break;

        /* apply any finished jobs OUTSIDE the lock, then re-check */
        vfs_drain_driver_kids_results();

        pthread_rwlock_rdlock(&_vfs_lock);
        father = vfs_get_node_by_id(node_id);
        bool done = (father == NULL) ||
            vfs_node_kids_loaded(father) || !father->kids_loading;
        pthread_rwlock_unlock(&_vfs_lock);
        if(done)
            break;

        /*
         * Wait for the fetch - unless its driver already let a listing run
         * out of budget, or enough threads are waiting as it is. The fetch
         * stays queued either way and the directory fills in when the
         * driver answers.
         */
        bool give_up = (waited >= KIDS_LOAD_WAIT_BUDGET_US);
        if(!give_up && counted == NULL) {
            if(health_kids_stalled(mount_pid)) {
                give_up = true;
            }
            else {
                bool guest = !driver_trusted(mount_pid);
                int32_t* waiters = guest ? &_kids_guest_waiters : &_kids_waiters;
                int32_t max = guest ? KIDS_LOAD_GUEST_WAITERS_MAX : KIDS_LOAD_WAITERS_MAX;
                if(__atomic_add_fetch(waiters, 1, __ATOMIC_ACQ_REL) > max) {
                    __atomic_sub_fetch(waiters, 1, __ATOMIC_ACQ_REL);
                    give_up = true;
                }
                else {
                    counted = waiters;
                }
            }
        }
        if(give_up) {
            /*
             * Do not pin this directory in a permanently "loading" state:
             * clearing the flag lets the next access look for the fetch
             * (and ride on it if it is still out) instead of trusting a
             * mark nobody may ever clear.
             */
            pthread_rwlock_wrlock(&_vfs_lock);
            father = vfs_get_node_by_id(node_id);
            if(father != NULL)
                father->kids_loading = 0;
            pthread_rwlock_unlock(&_vfs_lock);
            break;
        }

        usleep(step);
        waited += step;
        step *= 2;
        if(step > KIDS_LOAD_WAIT_STEP_MAX_US)
            step = KIDS_LOAD_WAIT_STEP_MAX_US;
    }

    if(counted != NULL)
        __atomic_sub_fetch(counted, 1, __ATOMIC_ACQ_REL);
}
