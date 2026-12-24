#include <kernel/posix_ipc.h>
#include <kernel/mailbox.h>
#include <kernel/mailbox_region.h>
#include <kernel/cap.h>
#include <mm/ipc_buffer.h>
#include <mm/mmu.h>
#include <kernel/kernel.h>
#include <kernel/core.h>
#include <kernel/system.h>
#include <ipc_msg.h>
#include <mm/kmalloc.h>
#include <kstring.h>
#include <stddef.h>

/* Lifecycle changes run under kernel_lock. Register rendezvous may instead
 * pin this lifetime (see mailbox_try_shard). No user pointer
 * survives a syscall. Handles are never recycled during a boot. */
#define MAX_ENDPOINTS 64
#define MAX_CALLS 512
#define MAX_CONNECTIONS 64 /* per address space */

typedef struct endpoint {
    struct endpoint *next, *hash_next;
    queue_t readers[CPU_MAX_CORES], writers;
#if defined(__aarch64__) && defined(KERNEL_SMP)
    int32_t rendezvous_lock;
#endif
    mailbox_region_hint_t region_hint;
    uint32_t adaptive_uuid, hot_core, streak, cursor;
    proc_space_t* owner;
    uint32_t id, capacity, head, count, accepts;
    uint32_t features, preferred_plus_one;
    int32_t pid;
    char name[IPC_NAME_MAX];
    ipc_envelope_t queue[];
} endpoint_t;

typedef struct connection {
    struct connection *next, *hash_next;
    proc_space_t* owner;
    endpoint_t* ep;
    uint32_t id;
} connection_t;

typedef struct waiter {
    struct waiter* next;
    proc_t* task;
    endpoint_t* ep;
    uint64_t deadline;
    uint32_t conn; /* zero for receivers */
    unsigned count;
    struct waiter** prev;
    queue_item_t endpoint_link;
    px_key_t keys[];
} waiter_t;

typedef struct mailbox_call call_t;
static ipc_fast_stats_t perf;
static ipc_sched_stats_t scheduling;
/* Writers hold exclusive admission or proc_lock while pinned. SVC needs a hint
 * before taking that lock. No ticket pointer escapes the critical section. */
static unsigned funded_count;
bool mailbox_budget_active(void) {
    return __atomic_load_n(&funded_count, __ATOMIC_RELAXED) != 0;
}

static void change_funded(int delta) {
    unsigned count = __atomic_load_n(&funded_count, __ATOMIC_RELAXED);
    __atomic_store_n(&funded_count, count + delta, __ATOMIC_RELAXED);
}

#define CACHE_LIMIT 8
typedef struct {
#if defined(__aarch64__) && defined(KERNEL_SMP)
    bool expect_turn;
    unsigned poll;
#endif
    call_t* spare_calls;
    waiter_t* spare_waiters;
    ipc_packet_t* spare_packets[CACHE_LIMIT];
    ipc_core_stats_t stats;
    ipc_shard_stats_t shard;
} __attribute__((aligned(64))) mailbox_cpu_t;

static mailbox_cpu_t cpus[CPU_MAX_CORES];

#if defined(__aarch64__) && defined(KERNEL_SMP)
/* Only the owner writes expect_turn, with IRQs masked. Publication and
 * withdrawal of the poll window serialize with inbox posting via proc_lock.
 * No proc_lock or kernel_lock is held while waiting. */
enum { POLL_OFF, POLL_ARMED, POLL_POSTED };

static inline void expect_remote_turn(void) {
    cpus[get_core_id()].expect_turn = true;
}

bool mailbox_arm_idle(void) {
    unsigned core = get_core_id();
    mailbox_cpu_t* cpu = &cpus[core];
    if(!cpu->expect_turn) return false;
    cpu->expect_turn = false;
    proc_t* p = get_current_proc();
    if(!p || !p->is_core_idle_proc) return false;
    proc_lock_enter();
    bool arm = !_cpu_cores[core].need_resched && !proc_mailbox_pending(core);
    if(arm) __atomic_store_n(&cpu->poll, POLL_ARMED, __ATOMIC_RELAXED);
    proc_lock_leave();
    return arm;
}

/* Remote producer holds proc_lock. A posted turn guarantees that the
 * idle CPU will run schedule() before leaving this SVC, even on timeout. */
bool mailbox_post_idle(unsigned core) {
    unsigned* state = &cpus[core].poll;
    if(__atomic_load_n(state, __ATOMIC_RELAXED) != POLL_ARMED) return false;
    __atomic_store_n(state, POLL_POSTED, __ATOMIC_RELAXED);
    return true;
}

bool mailbox_poll_idle(void) {
    unsigned core = get_core_id();
    unsigned* state = &cpus[core].poll;
    uint64_t stop = mailbox_clock() + mailbox_budget_hz() / 125000; /* 8 us */
    /* The counter sets the budget. A loose iteration guard only covers
     * a stalled counter: 512 spins took less than 0.5 us on HVF. */
    for(unsigned i = 0; i < 16384 && !_cpu_cores[core].need_resched; i++)
        if(__atomic_load_n(state, __ATOMIC_RELAXED) == POLL_POSTED ||
                mailbox_clock() >= stop) break;
    /* Recheck under the producer lock. Later edges will send an IPI. */
    proc_lock_enter();
    bool posted = __atomic_load_n(state, __ATOMIC_RELAXED) == POLL_POSTED;
    __atomic_store_n(state, POLL_OFF, __ATOMIC_RELAXED);
    proc_lock_leave();
    return posted;
}
#endif

ipc_core_stats_t* mailbox_core(unsigned core) {
    return &cpus[core].stats;
}

static uint64_t frequency(void) {
#ifdef __aarch64__
    uint64_t hz;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    return hz;
#else
    return 0;
#endif
}

void mailbox_trace(unsigned core, unsigned stage, uint64_t start, uint64_t end) {
    if(!start || end < start) return;
    ipc_stage_stats_t* s = &cpus[core].stats.stage[stage];
    uint64_t ticks = end - start, hz = frequency();
    if(!hz) return;
    s->samples++;
    s->total_ticks += ticks;
    if(ticks > s->max_ticks) s->max_ticks = ticks;
    unsigned b = 0;
    if(ticks >= hz) b = IPC_TRACE_BINS - 1;
    else while(b+1 < IPC_TRACE_BINS && ticks * 1000000 > (hz << b)) b++;
    s->bins[b]++;
}

/* Fixed windows, no carry and no backlog of timer events. An outstanding
 * donation owns the credit until it is returned, even across a boundary. */
static bool replenish(proc_t* p, uint64_t now, uint32_t* balance) {
    if(!p->mb_period || now < p->mb_refill_at) return false;
    uint64_t periods = (now - p->mb_refill_at) / p->mb_period + 1;
    p->mb_refill_at += periods * p->mb_period;
    *balance = p->mb_quota;
    mailbox_core(p->info.core)->refills += periods;
    return true;
}

static void refresh_credit(proc_t* p) {
    if(!p->mb_lent) replenish(p, _kernel_info.uptime_usec, &p->mb_credit);
}

/* Lower values are more urgent. Base priority stays owned by SYS_PROC_PRIORITY.
 * Per-receiver links permit out-of-order replies without stale restoration. */
static unsigned effective(proc_t* p) {
    return p->mb_boosted && p->mb_priority < p->info.priority ?
        p->mb_priority : p->info.priority;
}

static void reprioritize(proc_t* p) {
    unsigned best = p->info.priority;
    for(call_t* d = p->mb_donors; d; d = d->donor_next)
        if((!d->funded || d->remaining_us) && d->priority < best)
            best = d->priority;
    p->mb_priority = best;
    p->mb_boosted = best < p->info.priority;
    p->priority_count = best;
}

/* Only the most recently accepted synchronous request pays for execution.
 * Charge CPU time, excluding periods blocked or switched out. */
static void charge(proc_t* p) {
    call_t* t = p->mb_donors;
    if(!t || !t->remaining_us) return;
    uint64_t now = proc_mailbox_runtime(p);
    if(now <= p->mb_stamp) return;
    scheduling.charged_us += mailbox_debit(&t->remaining_us, &t->fraction,
                                            now - p->mb_stamp, mailbox_budget_hz());
    p->mb_stamp = now;
    if(!t->remaining_us) {
        scheduling.exhausted++;
        reprioritize(p);
    }
}

static void accept_call(call_t* t, proc_t* p) {
    t->receiver = p;
    if(!t->synchronous) return;
    charge(p);
    unsigned before = effective(p);
    t->donor_next = p->mb_donors;
    p->mb_donors = t;
    if(t->funded) p->mb_stamp = proc_mailbox_runtime(p);
    reprioritize(p);
    if(effective(p) < before) scheduling.boosts++;
}

static void release_context(call_t* t) {
    if(!t->synchronous) return;
    proc_t* p = t->receiver;
    if(p) {
        charge(p);
        call_t** link = &p->mb_donors;
        while(*link != t) link = &(*link)->donor_next;
        *link = t->donor_next;
        if(p->mb_donors && p->mb_donors->funded)
            p->mb_stamp = proc_mailbox_runtime(p);
        reprioritize(p);
    }
    if(t->funded) {
        if(mailbox_settle(&t->remaining_us, &t->fraction)) {
            scheduling.charged_us++;
            if(!t->remaining_us) scheduling.exhausted++;
        }
        t->caller->mb_credit = t->remaining_us;
        t->caller->mb_lent = false;
        change_funded(-1);
    }
    t->synchronous = false;
}
static ipc_packet_stats_t stats;
static endpoint_t* endpoints;
static connection_t* connections;
static waiter_t* waiters;
static uint32_t last_handle;
static void remove_queued(call_t* t);
static void finish(call_t* t, int error, ewokos_addr_t value);

/* Lower bound, not a second ownership list. Early completion may leave a
 * stale minimum, costing at most one extra scan when that time arrives. */
static uint64_t next_deadline;

static void track(uint64_t deadline) {
    if(deadline && (!next_deadline || deadline < next_deadline))
        next_deadline = deadline;
}

/* Handles stay positive, globally unique and immutable. The low bits
 * select a cache-line-isolated shard, the next bits select its bucket.
 * Lifecycle writers exclusively own the kernel gate for insert/unlink/free.
 * A shared admission therefore suffices for a read through the handle to
 * its endpoint. Never retain that pointer past the admission interval. */
#define HANDLE_BUCKETS 16
typedef struct {
    endpoint_t* endpoints[HANDLE_BUCKETS];
    connection_t* connections[HANDLE_BUCKETS];
} __attribute__((aligned(64))) handle_shard_t;
static handle_shard_t handles[CPU_MAX_CORES];

static endpoint_t** endpoint_slot(uint32_t id) {
    return &handles[id % CPU_MAX_CORES].endpoints[(id / CPU_MAX_CORES) % HANDLE_BUCKETS];
}

static connection_t** connection_slot(uint32_t id) {
    return &handles[id % CPU_MAX_CORES].connections[(id / CPU_MAX_CORES) % HANDLE_BUCKETS];
}

static endpoint_t* owned(proc_t* p, uint32_t id) {
    for(endpoint_t* e = *endpoint_slot(id); e; e = e->hash_next)
        if(e->id == id && e->owner == p->space) return e;
    return NULL;
}

static connection_t* connection(proc_t* p, uint32_t id) {
    for(connection_t* c = *connection_slot(id); c; c = c->hash_next)
        if(c->id == id && c->owner == p->space) return c;
    return NULL;
}

/* Ticket operations run under exclusive admission or shared admission +
 * proc_lock, including validation, quota check, publication and retirement.
 * A ticket routes to the issuing CPU even after thread migration. Use the
 * compile-time stride (not online CPUs) and never wrap the local sequence.
 * Each shard owns its teardown list as well as the lookup buckets. */
#define TICKET_BUCKETS 64
typedef struct {
    ipc_ticket_t sequence;
    call_t* calls;
    call_t* buckets[TICKET_BUCKETS];
} __attribute__((aligned(64))) ticket_shard_t;
static ticket_shard_t tickets[CPU_MAX_CORES];
static unsigned active_calls;

static bool call_limit(proc_t* p) {
    return p->mb_live >= IPC_TICKET_MAX || active_calls >= MAX_CALLS ||
        tickets[get_core_id()].sequence >= (~(ipc_ticket_t)0 / CPU_MAX_CORES);
}

static ipc_ticket_t issue_ticket(unsigned core) {
    return ++tickets[core].sequence * CPU_MAX_CORES + core;
}

static call_t** ticket_slot(ipc_ticket_t token) {
    return &tickets[token % CPU_MAX_CORES].buckets[(token / CPU_MAX_CORES) % TICKET_BUCKETS];
}

static call_t** lookup(ipc_ticket_t token) {
    static call_t* missing;
    for(call_t* t = *ticket_slot(token); t; t = t->hash_next)
        if(t->token == token) return t->prev;
    return &missing;
}

static void publish_call(call_t* t) {
    call_t** slot = ticket_slot(t->token);
    t->hash_next = *slot;
    *slot = t;
    ticket_shard_t* shard = &tickets[t->token % CPU_MAX_CORES];
    t->prev = &shard->calls;
    t->next = shard->calls;
    if(t->next) t->next->prev = &t->next;
    shard->calls = t;
    active_calls++;
    t->caller->mb_live++;
}

static call_t* alloc_call(proc_t* p, bool sync) {
    mailbox_cpu_t* cpu = &cpus[get_core_id()];
    call_t* t;
    if(sync && !p->mb_call.prev) {
        t = &p->mb_call;
        perf.call_hits++;
    } else if(cpu->spare_calls) {
        t = cpu->spare_calls;
        cpu->spare_calls = t->next;
        cpu->stats.cached_calls--;
        cpu->stats.cache_hits++;
        perf.call_hits++;
    } else {
        cpu->stats.cache_misses++;
        t = kmalloc(sizeof(*t));
        if(!t) return NULL;
    }
    *t = (call_t){.caller=p, .embedded=t == &p->mb_call, .token=issue_ticket(get_core_id())};
    t->synchronous = sync;
    t->priority = effective(p);
    return t;
}

static void recycle_call(call_t* t) {
    mailbox_cpu_t* cpu = &cpus[get_core_id()];
    t->prev = NULL;
    if(t->embedded) return;
    if(cpu->stats.cached_calls < CACHE_LIMIT) {
        t->next = cpu->spare_calls;
        cpu->spare_calls = t;
        cpu->stats.cached_calls++;
    } else kfree(t);
}

static void recycle_packet(ipc_packet_t* q) {
    mailbox_cpu_t* cpu = &cpus[get_core_id()];
    if(cpu->stats.cached_packets < CACHE_LIMIT) cpu->spare_packets[cpu->stats.cached_packets++] = q;
    else kfree(q);
}

static int create(proc_t* p, uint32_t capacity, ewokos_addr_t accepts) {
    if(accepts & ~(ewokos_addr_t)(IPC_ACCEPT_MOVE | IPC_ACCEPT_CAP))
        return IPC_MSG_INVALID;
    if(!capacity || capacity > IPC_QUEUE_MAX)
        return IPC_MSG_INVALID;
    unsigned total = 0, local = 0;
    for(endpoint_t* e = endpoints; e; e = e->next) {
        total++;
        if(e->owner == p->space)
            local++;
    }
    if(total >= MAX_ENDPOINTS || local >= 8 || last_handle == 0x7fffffff)
        return IPC_MSG_LIMIT;
    endpoint_t* e = kmalloc(sizeof(*e) + capacity * sizeof(ipc_envelope_t));
    if(!e)
        return IPC_MSG_NOMEM;
    memset(e, 0, sizeof(*e));
    e->id = ++last_handle;
    e->owner = p->space;
    e->capacity = capacity;
    e->accepts = accepts;
    e->next = endpoints;
    endpoints = e;
    e->hash_next = *endpoint_slot(e->id);
    *endpoint_slot(e->id) = e;
    return e->id;
}

static int connect_endpoint(proc_t* p, endpoint_t* e) {
    unsigned count = 0;
    for(connection_t* c = connections; c; c = c->next)
        if(c->owner == p->space)
            count++;
    if(count >= MAX_CONNECTIONS || last_handle == 0x7fffffff)
        return IPC_MSG_LIMIT;
    connection_t* c = kmalloc(sizeof(*c));
    if(!c)
        return IPC_MSG_NOMEM;
    c->owner = p->space;
    c->id = ++last_handle;
    c->ep = e;
    c->next = connections;
    connections = c;
    c->hash_next = *connection_slot(c->id);
    *connection_slot(c->id) = c;
    return c->id;
}

static bool authorized(proc_t* p, endpoint_t* e) {
    proc_t* target = proc_get(e->pid);
    if(!target || target->space != e->owner)
        return false;
    return (!(e->features & IPC_SERVICE_PRIVATE) &&
            !(target->space->ipc_server.flags & IPC_CAP_CHECK)) ||
        proc_cap_check_ep(p, e->pid, CAP_X);
}

static int service(proc_t* p, uint32_t op, uint32_t id, ewokos_addr_t arg) {
    ipc_service_t req;
    if(!user_read_ok(p, arg, sizeof(req)))
        return IPC_MSG_INVALID;
    memcpy(&req, (void*)arg, sizeof(req));
    if(req.version != IPC_PACKET_VERSION)
        return IPC_MSG_INVALID;
    if(op == EWOK_MB_ADVERTISE) {
        endpoint_t* e = owned(p, id);
        if(!e || e->features || e->name[0] || !req.features)
            return IPC_MSG_INVALID;
        for(endpoint_t* it = endpoints; it; it = it->next)
            if(it->owner == p->space && it->features)
                return IPC_MSG_BUSY;
        e->features = req.features;
        e->pid = proc_get_proc(p)->info.pid;
        return 0;
    }
    if(!user_write_ok(p, arg, sizeof(req)))
        return IPC_MSG_INVALID;
    for(endpoint_t* e = endpoints; e; e = e->next) {
        if(!e->features || e->pid != (int32_t)id)
            continue;
        if(!authorized(p, e))
            return IPC_MSG_DENIED;
        connection_t* c = connection(p, req.conn);
        int rc = c && c->ep == e ? (int)c->id : connect_endpoint(p, e);
        if(rc < 0)
            return rc;
        req.conn = rc;
        req.uuid = proc_get(e->pid)->info.uuid;
        req.features = e->features;
        memcpy((void*)arg, &req, sizeof(req));
        return 0;
    }
    return IPC_MSG_CLOSED;
}

static int named(proc_t* p, uint32_t op, uint32_t id, ewokos_addr_t arg) {
    char name[IPC_NAME_MAX];
    if(!user_read_ok(p, arg, sizeof(name)))
        return IPC_MSG_INVALID;
    memcpy(name, (void*)arg, sizeof(name));
    if(!name[0] || name[sizeof(name)-1])
        return IPC_MSG_INVALID;
    endpoint_t* e = endpoints;
    while(e && strcmp(e->name, name))
        e = e->next;
    if(op == EWOK_MB_PUBLISH) {
        if(e)
            return IPC_MSG_BUSY;
        e = owned(p, id);
        if(!e || e->features || e->name[0])
            return IPC_MSG_INVALID;
        memcpy(e->name, name, sizeof(name));
        return 0;
    }
    if(!e)
        return IPC_MSG_CLOSED;
    return connect_endpoint(p, e);
}

/* A wake only tells libc to recheck the predicate. Wake all matching
 * waiters so an interrupted or dying task cannot consume the only edge. */
static uint32_t epoch;

/* Each task has only one blocking syscall. Keep a backlink so matching
 * a waiting reader never has to search unrelated Watch/WaitSet entries. */
static void register_waiter(waiter_t* w) {
    w->prev = &waiters;
    w->next = waiters;
    if(waiters) waiters->prev = &w->next;
    waiters = w;
    w->task->mb_wait = w;
    if(w->ep) {
        queue_t* q = w->conn ? &w->ep->writers : &w->ep->readers[w->task->info.core];
        queue_link(q, &w->endpoint_link, w);
    }
    track(w->deadline);
}

static void release_waiter_on(waiter_t* w, mailbox_cpu_t* cpu) {
    *w->prev = w->next;
    if(w->next) w->next->prev = w->prev;
    w->task->mb_wait = NULL;
    queue_unlink(&w->endpoint_link);
    if(!w->count && cpu->stats.cached_waiters < CACHE_LIMIT) {
        w->next = cpu->spare_waiters;
        cpu->spare_waiters = w;
        cpu->stats.cached_waiters++;
    } else kfree(w);
}

static void release_waiter(waiter_t* w) {
    release_waiter_on(w, &cpus[get_core_id()]);
}

/* Publish each shard in one batch. No scan of unrelated waitsets. */
static void wake_queue(queue_t* q, uint32_t conn) {
    if(!q->head) return;
    proc_lock_enter();
    for(queue_item_t* it = q->head; it;) {
        waiter_t* w = it->data;
        it = it->next;
        if(conn && w->conn != conn) continue;
        proc_mailbox_notify(w->task, IPC_TRACE_REQUEST_WAKE);
        release_waiter(w);
    }
    proc_lock_leave();
}

static void wake(endpoint_t* ep, bool readers, uint32_t conn) {
    if(!readers) {
        wake_queue(&ep->writers, conn);
        return;
    }
    for(unsigned i=0; i<CPU_MAX_CORES && i<_sys_info.cores; i++)
        wake_queue(&ep->readers[i], 0);
}

/* Source identities are stable numbers, never references to user memory.
 * Old unfiltered sleepers still receive every event. */
void mailbox_event(unsigned type, uint64_t id, unsigned events, proc_space_t* scope) {
    epoch++;
    waiter_t** link = &waiters;
    while(*link) {
        waiter_t* w = *link;
        bool match = !w->ep && (!w->count || !type);
        if(!scope || w->task->space == scope) {
            for(unsigned i=0; !match && i<w->count; i++) {
                px_key_t* key = &w->keys[i];
                match = key->type == type && key->id == id &&
                    (events & (key->events | PX_HUP | PX_ERROR | 16u));
            }
        }
        if(!match) {
            if(w->count) px_stats.filtered++;
            link = &w->next;
            continue;
        }
        if(w->count) px_stats.delivered++;
        proc_wakeup(w->task);
        release_waiter(w);
    }
}

static void forget_wait(proc_t* task) {
    if(task->mb_wait) release_waiter(task->mb_wait);
}

static int park(proc_t* p, endpoint_t* ep, uint32_t conn, uint64_t deadline) {
    mailbox_cpu_t* cpu = &cpus[get_core_id()];
    waiter_t* w = cpu->spare_waiters;
    if(w) {
        cpu->spare_waiters = w->next;
        cpu->stats.cached_waiters--;
        cpu->stats.cache_hits++;
    } else {
        cpu->stats.cache_misses++;
        w = kmalloc(sizeof(*w));
    }
    if(!w) return IPC_MSG_NOMEM;
    *w = (waiter_t){.task=p, .ep=ep, .deadline=deadline, .conn=conn};
    register_waiter(w);
    return IPC_MSG_AGAIN;
}

static void drop_connection(connection_t** link) {
    connection_t* c = *link;
    endpoint_t* e = c->ep;
    if(e->features & IPC_SERVICE_REGION) {
        ipc_region_revoke(c->owner, c->id);
        /* A stalled service must not retain queued references. finish()
         * removes an entry and shifts subsequent entries toward head. */
        for(unsigned i = e->count; i > 0; i--) {
            ipc_reply_t token = e->queue[(e->head+i-1) % e->capacity].reply;
            call_t* t = token ? *lookup(token) : NULL;
            if(t && ipc_region_matches(t->loan, c->id))
                finish(t, IPC_MSG_CLOSED, 0);
        }
    }
    connection_t** bucket = connection_slot(c->id);
    while(*bucket != c) bucket = &(*bucket)->hash_next;
    *bucket = c->hash_next;
    *link = c->next;
    wake(c->ep, false, c->id);
    kfree(c);
}

static void drop_call(call_t** link) {
    call_t* call = *link;
    release_context(call);
    call_t** bucket = ticket_slot(call->token);
    while(*bucket != call) bucket = &(*bucket)->hash_next;
    *bucket = call->hash_next;
    *link = call->next;
    if(*link) (*link)->prev = link;
    active_calls--;
    if(call->caller) call->caller->mb_live--;
    /* Cancellation, endpoint teardown, exec and either task exiting. */
    ipc_loan_end(&call->loan);
    if(call->waiting)
        proc_wakeup(call->caller);
    if(call->packet)
        recycle_packet(call->packet);
    mailbox_event(PX_TICKET, call->token, PX_READ, NULL);
    recycle_call(call);
}

static void close_endpoint(endpoint_t** link) {
    endpoint_t* e = *link;
    endpoint_t** bucket = endpoint_slot(e->id);
    while(*bucket != e) bucket = &(*bucket)->hash_next;
    *bucket = e->hash_next;
    *link = e->next;
    wake(e, true, 0);
    for(connection_t** c = &connections; *c; )
        if((*c)->ep == e)
            drop_connection(c);
        else
            c = &(*c)->next;
    for(unsigned core=0; core<CPU_MAX_CORES; core++) {
        for(call_t** t = &tickets[core].calls; *t; )
            if((*t)->ep == e && (*t)->packet && (*t)->receiver && (*t)->loan) {
                (*t)->ep = NULL; /* receiver still owns a live view */
                t = &(*t)->next;
            }
            else if((*t)->ep == e)
                drop_call(t);
            else
                t = &(*t)->next;
    }
    mailbox_event(PX_ENDPOINT, e->id, PX_READ, NULL);
    kfree(e);
}

/* A queued grant is a value snapshot. Reusing or dropping the source
 * slot cannot substitute a different authority at receive time. */
static int prepare_grant(proc_t* p, call_t* t, ipc_message_t* msg) {
    proc_t* owner = proc_get_proc(p);
    ewokos_addr_t slot = msg->args[0], rights = msg->args[1];
    if(!owner || slot >= CNODE_SLOTS || !rights ||
            (rights & ~(ewokos_addr_t)(CAP_R | CAP_W | CAP_X | CAP_GRANT)))
        return IPC_MSG_INVALID;
    cap_t cap = owner->cnode.slots[slot];
    if(cap.type == CAP_INVALID || cap.type == CAP_ROOT ||
            !(cap.rights & CAP_GRANT) || (rights & cap.rights) != rights)
        return IPC_MSG_DENIED;
    cap.rights = rights;
    memcpy(t->grant, &cap, sizeof(cap));
    memset(msg->args, 0, sizeof(msg->args));
    msg->type = IPC_MSG_CAP;
    return 0;
}

static int deliver_grant(proc_t* p, call_t* t, ipc_message_t* msg) {
    proc_t* owner = proc_get_proc(p);
    if(!owner)
        return IPC_MSG_CLOSED;
    cap_t cap;
    memcpy(&cap, t->grant, sizeof(cap));
    int slot = cap_cnode_insert(&owner->cnode, &cap);
    if(slot < 0)
        return IPC_MSG_LIMIT;
    msg->args[0] = slot;
    msg->args[1] = cap.type;
    msg->args[2] = cap.rights;
    return 0;
}

static bool nonblocking_send(uint32_t op) {
    /* send_message aliases both Region operations to PACKET, but the
     * syscall epilogue sees their original values. No waiter on full. */
    return op == EWOK_MB_PACKET || op == EWOK_MB_REGION_SUBMIT || op == EWOK_MB_REGION_CALL ||
        op == EWOK_MB_TRY_SEND || op == EWOK_MB_ASYNC || op == EWOK_MB_LEND_ASYNC ||
        op == EWOK_MB_MOVE_ASYNC || op == EWOK_MB_GRANT_ASYNC;
}

#if defined(__aarch64__) && defined(KERNEL_SMP)
static bool deliver_queued_head(proc_t* p, endpoint_t* e, call_t* t);
static void adapt_region_reader(proc_t* p, endpoint_t* e, uint32_t conn);
#endif

static int send_message(proc_t* p, uint32_t op, uint32_t id, ewokos_addr_t arg) {
    connection_t* c = connection(p, id);
    if(!c)
        return IPC_MSG_CLOSED;
    endpoint_t* e = c->ep;
    bool region_call = op == EWOK_MB_REGION_CALL;
    bool region = region_call || op == EWOK_MB_REGION_SUBMIT;
    if(region)
        op = EWOK_MB_PACKET;
    bool packet = op == EWOK_MB_PACKET;
    if(packet != (e->features != 0) || (packet && !authorized(p, e)))
        return IPC_MSG_DENIED;
    bool lending = op == EWOK_MB_LEND || op == EWOK_MB_LEND_ASYNC;
    bool moving = op == EWOK_MB_MOVE || op == EWOK_MB_MOVE_ASYNC;
    bool granting = op == EWOK_MB_GRANT || op == EWOK_MB_GRANT_ASYNC;
    if((moving && !(e->accepts & IPC_ACCEPT_MOVE)) ||
            (granting && !(e->accepts & IPC_ACCEPT_CAP)))
        return IPC_MSG_DENIED;
    bool timed = packet || moving || granting || lending || op == EWOK_MB_CALL_UNTIL || op == EWOK_MB_ASYNC;
    bool call = timed || op == EWOK_MB_CALL;
    if(call && e->owner == p->space)
        return IPC_MSG_SELF;
    if(!user_read_ok(p, arg, packet ? sizeof(ipc_packet_t) : timed ? sizeof(ipc_submit_t) : sizeof(ipc_message_t)) ||
            (call && !user_write_ok(p, arg, region_call ? sizeof(ipc_packet_t) : sizeof(ipc_envelope_t))))
        return IPC_MSG_INVALID;

    uint64_t deadline = 0;
    if(timed) {
        memcpy(&deadline, (void*)(arg + offsetof(ipc_submit_t, deadline)), sizeof(deadline));
        if(deadline && deadline <= _kernel_info.uptime_usec)
            return IPC_MSG_TIMEOUT;
    }
    if(call && call_limit(p))
        return IPC_MSG_LIMIT;
    if(e->count == e->capacity) {
        if(nonblocking_send(op))
            return IPC_MSG_AGAIN;
        return park(p, e, id, deadline);
    }

    ipc_envelope_t env = {0};
    memcpy(&env.msg, (void*)arg, sizeof(env.msg));
    env.msg.type = call ? IPC_MSG_CALL : IPC_MSG_SCALAR;
    env.sender_pid = p->info.pid;
    env.sender_uuid = p->info.uuid;
    call_t* t = NULL;
    if(call) {
        t = alloc_call(p, op == EWOK_MB_CALL || op == EWOK_MB_CALL_UNTIL);
        if(!t) return IPC_MSG_NOMEM;
        env.reply = t->token;
        t->ep = e;
        t->deadline = deadline;
        if(packet) {
            mailbox_cpu_t* cpu = &cpus[get_core_id()];
            ipc_packet_t* q;
            if(cpu->stats.cached_packets) {
                perf.packet_hits++;
                cpu->stats.cache_hits++;
                q = cpu->spare_packets[--cpu->stats.cached_packets];
            } else {
                cpu->stats.cache_misses++;
                q = kmalloc(sizeof(*q));
            }
            if(!q) {
                recycle_call(t);
                return IPC_MSG_NOMEM;
            }
            memcpy(q, (void*)arg, offsetof(ipc_packet_t, data));
            int rc = 0;
            if(q->length > IPC_INLINE_MAX || (region ? q->handle : !q->handle && q->rights))
                rc = IPC_MSG_INVALID;
            else if(region) {
                env.msg = q->env.msg;
                env.msg.type = IPC_MSG_CALL;
                rc = ipc_region_begin(p->space, id, &env.msg, q->rights, &t->loan);
            }
            else if(q->handle) {
                env.msg.args[0] = q->handle;
                env.msg.args[1] = q->rights;
                rc = ipc_loan_begin(p->space, &env.msg, arg, sizeof(*q), &t->loan);
            }
            else
                env.msg.type = IPC_MSG_INLINE;
            if(rc) {
                recycle_packet(q);
                recycle_call(t);
                return rc;
            }
            q->handle = 0;
            q->result = 0;
            q->deadline = deadline;
            memcpy(q->data, (void*)(arg + offsetof(ipc_packet_t, data)), q->length);
            perf.payload_bytes += q->length;
            stats.submitted++;
            if(t->loan)
                stats.borrowed++;
            t->packet = q;
            /* Commit the initial wait with publication. Like PACKET_WAIT
             * this does not donate priority or retain a user address. */
            t->waiting = region_call;
        }
        if(lending || moving || granting) {
            /* Ownership includes write access, so require an exclusive
             * read/write source mapping even for raw syscalls. */
            if(moving)
                env.msg.args[1] = IPC_BUFFER_RW;
            int rc = granting ? prepare_grant(p, t, &env.msg) :
                ipc_loan_begin(p->space, &env.msg, arg, sizeof(ipc_submit_t), &t->loan);
            if(moving)
                env.msg.type = IPC_MSG_MOVE;
            if(rc) {
                recycle_call(t);
                return rc;
            }
        }
        publish_call(t);
        track(deadline);
        memcpy((void*)arg, &env, sizeof(env));
    }
    e->queue[(e->head + e->count) % e->capacity] = env;
    e->count++;
#if defined(__aarch64__) && defined(KERNEL_SMP)
    if(packet && e->adaptive_uuid) {
        if(region_call && e->count == 1)
            adapt_region_reader(p, e, id);
        else
            mailbox_region_pair(&e->region_hint, 0, 0, region_call);
    }
    if(op == EWOK_MB_CALL && e->count == 1 && deliver_queued_head(p, e, t))
        return 0;
#endif
    wake(e, true, 0);
    mailbox_event(PX_ENDPOINT, e->id, PX_READ, NULL);
    return 0;
}

static void pop(endpoint_t* e) {
    e->head = (e->head + 1) % e->capacity;
    e->count--;
    wake(e, false, 0);
}

static int receive(proc_t* p, uint32_t op, uint32_t id, ewokos_addr_t arg) {
    endpoint_t* e = owned(p, id);
    if(!e)
        return IPC_MSG_CLOSED;
    bool packet = op == EWOK_MB_PACKET_RECV;
    if(packet != (e->features != 0))
        return IPC_MSG_DENIED;
    if(!user_write_ok(p, arg, packet ? sizeof(ipc_packet_t) : sizeof(ipc_envelope_t)))
        return IPC_MSG_INVALID;
    if(!e->count)
        return op == EWOK_MB_TRY_RECEIVE ? IPC_MSG_AGAIN : park(p, e, 0, 0);
    ipc_envelope_t* env = &e->queue[e->head];
    if(env->reply) {
        call_t* t = *lookup(env->reply);
        if(!t)
            return IPC_MSG_CLOSED;
        bool transfer = env->msg.type == IPC_MSG_MOVE || env->msg.type == IPC_MSG_CAP;
        if(t->loan || transfer) {
            int rc;
            if(env->msg.type == IPC_MSG_MOVE)
                rc = ipc_move_deliver(&t->loan, p->space, &env->msg);
            else if(env->msg.type == IPC_MSG_CAP)
                rc = deliver_grant(p, t, &env->msg);
            else
                rc = ipc_loan_deliver(t->loan, p->space, &env->msg);
            if(rc) {
                /* Remove the undeliverable head and restore the owner.
                 * The next receive can then make progress. */
                finish(t, rc, 0);
                return rc;
            }
        }
        if(packet) {
            stats.received++;
            if(t->loan)
                t->deadline = 0;
            t->packet->env = *env;
            memcpy((void*)arg, t->packet, offsetof(ipc_packet_t, data) + t->packet->length);
        }
        if(transfer) {
            env->reply = 0;
            finish(t, 0, 0);
        }
        else
            accept_call(t, p);
    }
    if(!packet)
        memcpy((void*)arg, env, sizeof(*env));
    pop(e);
    return 0;
}

/* Only one terminal transition can win under kernel_lock. Keep the result
 * until collection even if the server immediately closes its endpoint. */
static void finish(call_t* t, int error, ewokos_addr_t value) {
    if(error == IPC_MSG_TIMEOUT && t->packet)
        stats.expired++;
    if(error && !t->receiver)
        remove_queued(t);
    int restore = ipc_loan_end(&t->loan);
    if(restore)
        error = restore;
    bool synchronous = t->synchronous; /* release_context clears this flag */
    release_context(t);
    t->status = error ? error : 1;
    t->value = value;
    t->ep = NULL;
    t->receiver = NULL;
    t->deadline = 0;
    mailbox_event(PX_TICKET, t->token, PX_READ, NULL);
    if(t->waiting) {
        t->waiting = false;
        if(synchronous) proc_mailbox_notify(t->caller, IPC_TRACE_REPLY_WAKE);
        else proc_wakeup(t->caller);
    }
}

/* Boot CPU timer, serialized with delivery, cancellation and teardown. */
void mailbox_tick(uint64_t now) {
    if(mailbox_budget_active()) {
        for(unsigned core=0; core<CPU_MAX_CORES; core++) {
            for(call_t* t = tickets[core].calls; t; t = t->next) {
                if(!t->synchronous || !t->funded) continue;
                proc_t* p = t->receiver;
                if(p && p->mb_donors == t) charge(p);
                if(replenish(t->caller, now, &t->remaining_us)) {
                    t->fraction = 0;
                    if(!p) continue;
                    if(p->mb_donors == t) p->mb_stamp = proc_mailbox_runtime(p);
                    reprioritize(p);
                }
            }
        }
    }
    if(!next_deadline || now < next_deadline)
        return;
    next_deadline = 0;
    for(unsigned core=0; core<CPU_MAX_CORES; core++) {
        for(call_t* t = tickets[core].calls; t; t = t->next) {
            if(t->deadline && t->deadline <= now)
                finish(t, IPC_MSG_TIMEOUT, 0);
            else
                track(t->deadline);
        }
    }
    for(waiter_t** link = &waiters; *link; ) {
        waiter_t* w = *link;
        if(w->deadline && w->deadline <= now) {
            proc_wakeup(w->task); /* retry rechecks the absolute deadline */
            release_waiter(w);
        }
        else {
            track(w->deadline);
            link = &w->next;
        }
    }
}

#ifdef __aarch64__
static inline uint64_t ticks(void);
#endif

/* The caller reserves the next delivery or waiter before committing
 * a combined reply. AGAIN means reply committed, retry only RECEIVE.
 * Any reservation failure must leave the original token usable. */
static int commit_reply(context_t* ctx, proc_t* p, bool combined, int rc,
                        ipc_msg_result_t r, call_t* t) {
#ifdef __aarch64__
    if(t->dispatched) {
        uint64_t now = ticks();
        proc_t* client = t->caller;
        proc_lock_enter();
        if(client->info.state == BLOCK && client->mb_frame == EWOK_MB_REG_CALL &&
                client->ctx.gpr[1] == t->token) {
            client->ctx.gpr[0] = 0;
            client->ctx.gpr[1] = r.value;
            perf.service_ticks += now - t->dispatched;
            mailbox_trace(p->info.core, IPC_TRACE_SERVICE, t->service_start, now);
            perf.reg_replies++;
            proc_t* head = proc_get_core_ready(p->info.core);
            bool remote = client->info.core != p->info.core;
            bool direct = ctx && !remote && !p->wake_pending &&
                p->info.state == RUNNING && !client->block_by &&
                (!head || effective(head) >= effective(client)) &&
                (!combined || rc == IPC_MSG_AGAIN);
            if(direct || (remote && !client->block_by)) {
                t->waiting = false;
                drop_call(t->prev);
                if(remote) {
                    scheduling.remote_returns++;
                    proc_mailbox_remote(client, IPC_TRACE_REPLY_WAKE);
                } else {
                    scheduling.direct_returns++;
                    ctx->gpr[0] = rc;
                    if(combined) {
                        p->mb_frame = EWOK_MB_REG_RECV;
                        proc_mailbox_handoff(ctx, p, client);
                    } else {
                        proc_switch_multi_core(ctx, client, p->info.core);
                    }
                }
            } else drop_call(t->prev);
            perf.reply_ticks += ticks() - now;
            proc_lock_leave();
            return rc;
        }
        proc_lock_leave();
    }
#endif
#if defined(__aarch64__) && defined(KERNEL_SMP)
    if(combined && rc == IPC_MSG_AGAIN && t->synchronous &&
            t->caller->info.core != p->info.core)
        expect_remote_turn();
#endif
    finish(t, 0, r.value);
    return rc;
}

static int reply(context_t* ctx, proc_t* p, uint32_t op, ipc_reply_t id, ewokos_addr_t arg) {
    ipc_msg_result_t r;
    bool combined = op == EWOK_MB_REPLY_RECEIVE;
    if(combined) {
        ipc_envelope_t env;
        if(!user_read_ok(p, arg, sizeof(env)))
            return IPC_MSG_INVALID;
        memcpy(&env, (void*)arg, sizeof(env));
        r.token = env.reply;
        r.value = env.msg.args[0];
    }
    else if(op == EWOK_MB_REG_REPLY) {
        r.token = id;
        r.value = arg;
    }
    else {
        if(!user_read_ok(p, arg, sizeof(r)))
            return IPC_MSG_INVALID;
        memcpy(&r, (void*)arg, sizeof(r));
    }
    call_t* t = *lookup(r.token);
    if(!t || t->status != 0)
        return IPC_MSG_CLOSED;
    if(t->receiver != p || t->packet)
        return IPC_MSG_DENIED;

    int rc = 0;
    if(combined) {
        rc = receive(p, EWOK_MB_RECEIVE, id, arg);
        if(rc != 0 && rc != IPC_MSG_AGAIN)
            return rc;
    }
    return commit_reply(ctx, p, combined, rc, r, t);
}

static int collect(proc_t* p, uint32_t op, ewokos_addr_t arg) {
    ipc_timed_wait_t req = {0};
    uint32_t size = op == EWOK_MB_WAIT_UNTIL ? sizeof(req) : sizeof(req.result);
    if(!user_read_ok(p, arg, size) ||
            (op != EWOK_MB_CANCEL && !user_write_ok(p, arg, sizeof(req.result))))
        return IPC_MSG_INVALID;
    memcpy(&req, (void*)arg, size);
    call_t** link = lookup(req.result.token);
    call_t* t = *link;
    if(!t)
        return IPC_MSG_CLOSED;
    if(t->caller != p)
        return IPC_MSG_DENIED;
    if(t->packet && op != EWOK_MB_CANCEL)
        return IPC_MSG_INVALID;
    if(op == EWOK_MB_CANCEL && t->packet && t->receiver && t->loan) {
        t->cancel_requested = true;
        return IPC_MSG_BUSY; /* cooperative, caller must still collect */
    }
    if(op == EWOK_MB_CANCEL && t->status > 0)
        return IPC_MSG_BUSY; /* do not lose a reply that won the race */
    if(t->status < 0) {
        int error = t->status;
        drop_call(link);
        return error;
    }
    if(op == EWOK_MB_CANCEL) {
        bool delivered = t->receiver != NULL;
        if(!delivered)
            remove_queued(t);
        drop_call(link);
        return delivered ? IPC_MSG_DELIVERED : 0;
    }
    if(t->status == 0) {
        if(op == EWOK_MB_TRY_WAIT)
            return IPC_MSG_AGAIN;
        if(req.deadline && (!t->deadline || req.deadline < t->deadline)) {
            if(req.deadline <= _kernel_info.uptime_usec) {
                finish(t, IPC_MSG_TIMEOUT, 0);
                drop_call(link);
                return IPC_MSG_TIMEOUT;
            }
            t->deadline = req.deadline;
            track(t->deadline);
        }
#if defined(__aarch64__) && defined(KERNEL_SMP)
        if(t->synchronous && t->receiver) {
            if(t->receiver->info.core != p->info.core)
                expect_remote_turn();
            else
                p->mb_frame = EWOK_MB_WAIT;
        }
#endif
        t->waiting = true;
        return IPC_MSG_AGAIN;
    }
    req.result.value = t->value;
    memcpy((void*)arg, &req.result, sizeof(req.result));
    drop_call(link);
    return 0;
}

static int packet_result(proc_t* p, uint32_t op, ewokos_addr_t arg) {
    ipc_reply_t token;
    if(!user_read_ok(p, arg, sizeof(ipc_packet_t)))
        return IPC_MSG_INVALID;
    memcpy(&token, (void*)(arg + offsetof(ipc_packet_t, env.reply)), sizeof(token));
    call_t** link = lookup(token);
    call_t* t = *link;
    if(!t || !t->packet)
        return IPC_MSG_CLOSED;
    if(op == EWOK_MB_PACKET_REPLY || op == EWOK_MB_PACKET_REPLY_RECV) {
        if(t->receiver != p)
            return IPC_MSG_DENIED;
        uint32_t len;
        memcpy(&len, (void*)(arg + offsetof(ipc_packet_t, length)), sizeof(len));
        if(len > IPC_INLINE_MAX)
            return IPC_MSG_INVALID;
        ipc_packet_t* q = t->packet;
        memset(q, 0, offsetof(ipc_packet_t, data));
        q->length = len;
        memcpy(&q->result, (void*)(arg + offsetof(ipc_packet_t, result)), sizeof(q->result));
        memcpy(q->data, (void*)(arg + offsetof(ipc_packet_t, data)), len);
        perf.payload_bytes += len;
        /* The reply may revoke the receiver's loan mapping. Clear this
         * marker before finish, and revalidate the next receive buffer. */
        if(op == EWOK_MB_PACKET_REPLY_RECV)
            memset((void*)(arg + offsetof(ipc_packet_t, env.reply)), 0, sizeof(token));
        stats.replies++;
        if(!t->caller)
            drop_call(link);
        else
            finish(t, 0, 0);
        return 0;
    }
    if(t->caller != p)
        return IPC_MSG_DENIED;
    if(!user_write_ok(p, arg, sizeof(ipc_packet_t)))
        return IPC_MSG_INVALID;
    if(!t->status) {
        t->waiting = true;
        return IPC_MSG_AGAIN;
    }
    int rc = t->status < 0 ? t->status : 0;
    if(!rc)
        memcpy((void*)arg, t->packet, offsetof(ipc_packet_t, data) + t->packet->length);
    drop_call(link);
    return rc;
}

static int subscribe(proc_t* p, uint64_t deadline, const px_key_t* keys, unsigned count) {
    waiter_t* w = kmalloc(sizeof(*w) + count*sizeof(*keys));
    if(!w) return IPC_MSG_NOMEM;
    *w = (waiter_t){.task=p, .deadline=deadline, .count=count};
    memcpy(w->keys, keys, count*sizeof(*keys));
    for(unsigned i=0; i<count; i++) {
        px_key_t* key = &w->keys[i];
        if(key->type == PX_OBJECT) {
            key->id = px_object_id(p->space, key->id);
            if(!key->id) {
                kfree(w);
                return IPC_MSG_INVALID;
            }
        } else if(key->type == PX_LISTENER) {
            key->type = PX_OBJECT;
        } else if(key->type == PX_TICKET) {
            call_t* t = *lookup(key->id);
            if(!t || t->caller != p) {
                kfree(w);
                return IPC_MSG_DENIED;
            }
        } else if(key->type == PX_ENDPOINT && !owned(p, key->id)) {
            kfree(w);
            return IPC_MSG_DENIED;
        }
    }
    register_waiter(w);
    px_stats.subscriptions++;
    return IPC_MSG_AGAIN;
}

/* Readiness only. Expiry of the set never consumes a ticket. */
static int wait_any(proc_t* p, ewokos_addr_t arg) {
    ipc_waitset_t set;
    if(!user_read_ok(p, arg, sizeof(set)))
        return IPC_MSG_INVALID;
    memcpy(&set, (void*)arg, sizeof(set));
    if(!set.count || set.count > IPC_TICKET_MAX)
        return IPC_MSG_INVALID;
    int ready = -1;
    for(unsigned i = 0; i < set.count; i++) {
        if(!!set.tickets[i] == !!set.endpoints[i])
            return IPC_MSG_INVALID;
        if(set.tickets[i]) {
            call_t* t = *lookup(set.tickets[i]);
            if(t && t->caller != p)
                return IPC_MSG_DENIED;
            if(ready < 0 && (!t || t->status))
                ready = i;
        }
        else {
            endpoint_t* e = owned(p, set.endpoints[i]);
            if(ready < 0 && (!e || e->count))
                ready = i;
        }
    }
    if(ready >= 0)
        return ready;
    if(set.deadline && set.deadline <= _kernel_info.uptime_usec)
        return IPC_MSG_TIMEOUT;
    stats.waits++;
    px_key_t keys[IPC_TICKET_MAX];
    for(unsigned i=0; i<set.count; i++)
        keys[i] = set.tickets[i] ? (px_key_t){set.tickets[i], PX_TICKET, PX_READ} :
            (px_key_t){set.endpoints[i], PX_ENDPOINT, PX_READ};
    return subscribe(p, set.deadline, keys, set.count);
}

static int dispatch(proc_t* p, uint32_t op, uint32_t id, ewokos_addr_t arg) {
    switch(op) {
    case EWOK_MB_POSIX:
        return px_dispatch(p, id, arg);
    case EWOK_MB_EPOCH:
        if(!user_write_ok(p, arg, sizeof(epoch)))
            return IPC_MSG_INVALID;
        memcpy((void*)arg, &epoch, sizeof(epoch));
        return 0;
    case EWOK_MB_WATCH: {
        px_watch_t req;
        if(!user_read_ok(p, arg, sizeof(req))) return IPC_MSG_INVALID;
        memcpy(&req, (void*)arg, sizeof(req));
        if(!req.count || req.count > 1024 ||
                !user_read_ok(p, req.keys, req.count*sizeof(px_key_t))) return IPC_MSG_INVALID;
        if(id != epoch || (req.deadline && req.deadline <= _kernel_info.uptime_usec))
            return 0;
        return subscribe(p, req.deadline, (const px_key_t*)req.keys, req.count);
    }
    case EWOK_MB_SLEEP: {
        uint64_t until;
        if(!user_read_ok(p, arg, sizeof(until)))
            return IPC_MSG_INVALID;
        memcpy(&until, (void*)arg, sizeof(until));
        if(id != epoch || (until && until <= _kernel_info.uptime_usec))
            return 0;
        return park(p, NULL, 0, until);
    }
    case EWOK_MB_CANCEL_PENDING: {
        ipc_reply_t token;
        if(!user_read_ok(p, arg, sizeof(token)))
            return IPC_MSG_INVALID;
        memcpy(&token, (void*)arg, sizeof(token));
        call_t* t = *lookup(token);
        if(!t || !t->packet || !t->receiver)
            return IPC_MSG_CLOSED;
        if(t->receiver != p)
            return IPC_MSG_DENIED;
        return t->cancel_requested || !t->caller || !t->ep;
    }
#if defined(__aarch64__) && defined(KERNEL_SMP)
    case EWOK_MB_SHARD_STATS: {
        if(id >= CPU_MAX_CORES || id >= _sys_info.cores ||
                !user_write_ok(p, arg, sizeof(ipc_shard_stats_t))) return IPC_MSG_INVALID;
        ipc_shard_stats_t* s = &cpus[id].shard;
        ipc_shard_stats_t out = {s->calls, s->replies,
            __atomic_load_n(&s->fallback, __ATOMIC_RELAXED)};
        memcpy((void*)arg, &out, sizeof(out));
        return 0;
    }
#endif
    case EWOK_MB_CORE_STATS: {
        if(id >= CPU_MAX_CORES || id >= _sys_info.cores ||
                !user_write_ok(p, arg, sizeof(ipc_core_stats_t))) return IPC_MSG_INVALID;
        ipc_core_stats_t out;
        proc_lock_enter();
        out = *mailbox_core(id);
        out.pending = proc_mailbox_pending(id);
        proc_lock_leave();
        out.frequency = frequency();
        memcpy((void*)arg, &out, sizeof(out));
        return 0;
    }
    case EWOK_MB_ADAPT: {
#ifdef __aarch64__
        endpoint_t* e = owned(p, id);
        if(!e) return IPC_MSG_CLOSED;
        if((e->features && !(e->features & IPC_SERVICE_REGION)) || arg > 1)
            return IPC_MSG_INVALID;
        e->adaptive_uuid = arg ? p->info.uuid : 0;
        e->region_hint = (mailbox_region_hint_t){0};
        e->streak = 0;
        e->preferred_plus_one = p->info.core + 1;
        return 0;
#else
        return IPC_MSG_DENIED;
#endif
    }
    case EWOK_MB_PERIODIC:
        if(!id || id > IPC_BUDGET_MAX_US || arg < id || arg < 1000 ||
                arg > 1000000000u) return IPC_MSG_INVALID;
        if(p->mb_lent) return IPC_MSG_BUSY;
        p->mb_period = arg;
        p->mb_quota = p->mb_credit = id;
        p->mb_refill_at = _kernel_info.uptime_usec + arg;
        return 0;
    case EWOK_MB_BUDGET:
        if(id > IPC_BUDGET_MAX_US) return IPC_MSG_INVALID;
        if(p->mb_lent) return IPC_MSG_BUSY;
        p->mb_period = 0;
        p->mb_credit = id;
        return 0;
    case EWOK_MB_SCHED_STATS: {
        if(!user_write_ok(p, arg, sizeof(scheduling))) return IPC_MSG_INVALID;
        charge(p);
        refresh_credit(p);
        ipc_sched_stats_t out = scheduling;
        out.base_priority = p->info.priority;
        out.effective_priority = effective(p);
        out.available_us = p->mb_credit;
        out.borrowed_us = p->mb_donors ? p->mb_donors->remaining_us : 0;
        memcpy((void*)arg, &out, sizeof(out));
        return 0;
    }
    case EWOK_MB_FAST_STATS:
        if(!user_write_ok(p, arg, sizeof(perf))) return IPC_MSG_INVALID;
#ifdef __aarch64__
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(perf.frequency));
#endif
        memcpy((void*)arg, &perf, sizeof(perf));
        return 0;
    case EWOK_MB_PACKET_REPLY_RECV: {
        endpoint_t* e = owned(p, id);
        if(!e || !e->features) return IPC_MSG_CLOSED;
        if(!user_write_ok(p, arg, sizeof(ipc_packet_t))) return IPC_MSG_INVALID;
        int rc = packet_result(p, op, arg);
        if(rc) return rc;
        /* Reply committed. Never retry this operation after a wake. */
        perf.combined++;
        return receive(p, EWOK_MB_PACKET_RECV, id, arg);
    }
    case EWOK_MB_STATS:
        if(!user_write_ok(p, arg, sizeof(stats)))
            return IPC_MSG_INVALID;
        memcpy((void*)arg, &stats, sizeof(stats));
        return 0;
    case EWOK_MB_ADVERTISE:
    case EWOK_MB_RESOLVE:
        return service(p, op, id, arg);
    case EWOK_MB_WAIT_ANY:
        return wait_any(p, arg);
    case EWOK_MB_PACKET_WAIT:
    case EWOK_MB_PACKET_REPLY:
        return packet_result(p, op, arg);
    case EWOK_MB_REGION_REGISTER: {
        connection_t* c = connection(p, id);
        if(!c) return IPC_MSG_CLOSED;
        if(!(c->ep->features & IPC_SERVICE_REGION) || !authorized(p, c->ep))
            return IPC_MSG_DENIED;
        if(c->ep->owner == p->space) return IPC_MSG_SELF;
        return ipc_buffer_dispatch(p, op, id, arg);
    }
    case EWOK_MB_REGION_UNREGISTER:
    case EWOK_MB_REGION_STATS:
    case EWOK_MB_DMA_BEGIN:
    case EWOK_MB_DMA_END:
    case EWOK_MB_DMA_STATS:
    case EWOK_MB_BUFFER_ALLOC_DMA:
    case EWOK_MB_BUFFER_PIN:
    case EWOK_MB_BUFFER_UNPIN:
    case EWOK_MB_BUFFER_ALLOC:
    case EWOK_MB_BUFFER_MAP:
    case EWOK_MB_BUFFER_UNMAP:
    case EWOK_MB_BUFFER_FREE:
    case EWOK_MB_BUFFER_INFO:
        return ipc_buffer_dispatch(p, op, id, arg);
    case EWOK_MB_CREATE:
        return create(p, id, 0);
    case EWOK_MB_CREATE_EX:
        return create(p, id, arg);
    case EWOK_MB_PUBLISH:
    case EWOK_MB_CONNECT:
        return named(p, op, id, arg);
    case EWOK_MB_DISCONNECT:
        for(connection_t** c = &connections; *c; c = &(*c)->next)
            if((*c)->id == id && (*c)->owner == p->space) {
                drop_connection(c);
                return 0;
            }
        return IPC_MSG_CLOSED;
    case EWOK_MB_CLOSE:
        for(endpoint_t** e = &endpoints; *e; e = &(*e)->next)
            if((*e)->id == id && (*e)->owner == p->space) {
                close_endpoint(e);
                return 0;
            }
        return IPC_MSG_CLOSED;
    case EWOK_MB_REGION_CALL:
    case EWOK_MB_REGION_SUBMIT:
    case EWOK_MB_PACKET:
    case EWOK_MB_SEND:
    case EWOK_MB_TRY_SEND:
    case EWOK_MB_MOVE:
    case EWOK_MB_MOVE_ASYNC:
    case EWOK_MB_GRANT:
    case EWOK_MB_GRANT_ASYNC:
    case EWOK_MB_LEND:
    case EWOK_MB_LEND_ASYNC:
    case EWOK_MB_ASYNC:
    case EWOK_MB_CALL_UNTIL:
    case EWOK_MB_CALL:
        return send_message(p, op, id, arg);
    case EWOK_MB_PACKET_RECV:
    case EWOK_MB_RECEIVE:
    case EWOK_MB_TRY_RECEIVE:
        return receive(p, op, id, arg);
    case EWOK_MB_WAIT:
    case EWOK_MB_WAIT_UNTIL:
    case EWOK_MB_TRY_WAIT:
    case EWOK_MB_CANCEL:
        return collect(p, op, arg);
    case EWOK_MB_REPLY:
    case EWOK_MB_REPLY_RECEIVE:
        return reply(NULL, p, op, id, arg);
    default:
        return IPC_MSG_INVALID;
    }
}

#ifdef __aarch64__
static inline uint64_t ticks(void) {
    uint64_t value;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(value));
    return value;
}

/* Move credit only after admission. All terminal paths use release_context. */
static void fund_call(call_t* t, context_t* ctx) {
    if(ctx->gpr[1] != EWOK_MB_REG_DONATE) return;
    t->funded = true;
    t->remaining_us = t->caller->mb_credit;
    t->caller->mb_credit = 0;
    t->caller->mb_lent = true;
    change_funded(1);
    scheduling.donations++;
}

/* A miss commits once to the FIFO and returns its ticket in x1. */
static int enqueue_registers(context_t* ctx, proc_t* p, endpoint_t* e) {
    if(e->count == e->capacity) return IPC_MSG_BUSY;
    call_t* t = alloc_call(p, true);
    if(!t) return IPC_MSG_NOMEM;
    t->ep = e;
    fund_call(t, ctx);
    publish_call(t);
    ipc_envelope_t env = {.msg = {.type=IPC_MSG_CALL, .opcode=ctx->gpr[3]},
        .reply=t->token, .sender_pid=p->info.pid, .sender_uuid=p->info.uuid};
    for(unsigned i=0; i<4; i++) env.msg.args[i] = ctx->gpr[i+4];
    e->queue[(e->head + e->count) % e->capacity] = env;
    e->count++;
    wake(e, true, 0);
    mailbox_event(PX_ENDPOINT, e->id, PX_READ, NULL);
    ctx->gpr[1] = t->token;
    return IPC_MSG_AGAIN;
}

/* Local FIFO first. Round-robin the other shards for shared servers. */
static proc_t* waiting_reader(endpoint_t* e, unsigned core, unsigned* cursor) {
    if(e->readers[core].head) return ((waiter_t*)e->readers[core].head->data)->task;
    unsigned count = _sys_info.cores < CPU_MAX_CORES ? _sys_info.cores : CPU_MAX_CORES;
    for(unsigned n=0; n<count; n++) {
        unsigned i = (e->cursor+n) % count;
        if(e->readers[i].head) {
            *cursor = (i+1) % count;
            return ((waiter_t*)e->readers[i].head->data)->task;
        }
    }
    return NULL;
}

static bool move_reader(endpoint_t* e, proc_t* peer, unsigned core) {
    if(proc_mailbox_load(core) > proc_mailbox_load(peer->info.core)+1 ||
            peer->wake_pending || peer->mb_donors || queue_linked(&peer->ready_item)) return false;
    peer->info.core = core;
    e->preferred_plus_one = core + 1;
    mailbox_core(core)->migrations++;
    return true;
}

/* Only move an opted-in parked receiver. Require sustained demand
 * and avoid adding work to a core with a longer runnable queue. */
static void adapt(endpoint_t* e, proc_t* peer, unsigned core) {
    if(!e->adaptive_uuid || peer->info.uuid != e->adaptive_uuid) return;
    if(e->hot_core != core || peer->info.core == core) {
        e->hot_core = core;
        e->streak = 0;
    }
    if(peer->info.core == core || ++e->streak < 8) return;
    e->streak = 0;
    move_reader(e, peer, core);
}

static bool ready_for_call(proc_t* p, proc_t* peer) {
    proc_t* head = proc_get_core_ready(peer->info.core);
    return (peer->info.core != p->info.core || !head || effective(head) >= effective(p)) &&
        peer->info.state == BLOCK && !peer->block_by &&
        peer->mb_frame == EWOK_MB_REG_RECV && p->info.state == RUNNING && !p->wake_pending;
}

#ifdef KERNEL_SMP
static waiter_t* sole_reader(endpoint_t* e) {
    waiter_t* w = NULL;
    for(unsigned i=0; i<CPU_MAX_CORES && i<_sys_info.cores; i++) {
        queue_item_t* item = e->readers[i].head;
        if(!item) continue;
        if(w || item->next) return NULL;
        w = item->data;
    }
    return w;
}

/* The packet stays in the FIFO. Adapt only a sole opted-in receiver
 * parked on this endpoint. wake() unlinks the old shard's waiter before
 * the thread runs, so a change of core never moves a live queue item. */
static void adapt_region_reader(proc_t* p, endpoint_t* e, uint32_t conn) {
    waiter_t* w = e->readers[p->info.core].head ? NULL : sole_reader(e);
    if(!w) {
        mailbox_region_pair(&e->region_hint, 0, 0, true);
        return;
    }
    proc_t* peer = w->task;
    proc_lock_enter();
    proc_t* local = proc_get_core_ready(p->info.core);
    bool eligible = peer->info.uuid == e->adaptive_uuid &&
        peer->space == e->owner && peer->mb_wait == w &&
        peer->mb_frame == EWOK_MB_PACKET_RECV && peer->info.state == BLOCK &&
        !peer->block_by && !p->wake_pending && p->info.state == RUNNING &&
        peer->info.core != p->info.core && (!local || effective(local) >= effective(p));
    if(mailbox_region_pair(&e->region_hint, eligible ? conn : 0, p->info.core, true) &&
            move_reader(e, peer, p->info.core))
        mailbox_region_moved(&e->region_hint);
    proc_lock_leave();
}

/* A queued CALL still allocates a ticket and returns before WAIT. Complete a
 * single already parked RECEIVE from the FIFO head while holding the writer
 * lock. This removes the retry trap without handing off the CPU: a local
 * receiver enters the normal ready queue and the caller still issues WAIT.
 * Keep contested queues, legacy receive frames and non-scalar operations on
 * the ordinary wake path. No access to another address space is needed. */
static bool deliver_queued_head(proc_t* p, endpoint_t* e, call_t* t) {
    waiter_t* w = sole_reader(e);
    if(!w) return false;
    proc_t* peer = w->task;
    proc_lock_enter();
    if(peer->space != e->owner || peer->mb_wait != w || peer->wake_pending ||
            !ready_for_call(p, peer)) {
        proc_lock_leave();
        return false;
    }
    ipc_envelope_t* env = &e->queue[e->head];
    accept_call(t, peer);
    release_waiter_on(w, &cpus[peer->info.core]);
    peer->ctx.gpr[0] = 1;
    peer->ctx.gpr[1] = env->reply;
    peer->ctx.gpr[2] = env->sender_pid;
    peer->ctx.gpr[3] = env->sender_uuid;
    peer->ctx.gpr[4] = env->msg.opcode;
    for(unsigned i=0; i<4; i++) peer->ctx.gpr[i+5] = env->msg.args[i];
    pop(e);
    if(peer->info.core == p->info.core)
        proc_wakeup(peer);
    else
        proc_mailbox_remote(peer, IPC_TRACE_REQUEST_WAKE);
    proc_lock_leave();
    mailbox_event(PX_ENDPOINT, e->id, PX_READ, NULL);
    return true;
}
#endif

/* Entry holds proc_lock. Admission guarantees an available embedded call. */
static void handoff_call(context_t* ctx, proc_t* p, endpoint_t* e, proc_t* peer,
                         uint64_t start) {
    bool remote = peer->info.core != p->info.core;
    if(remote && e->adaptive_uuid) {
        proc_t* local = proc_get_core_ready(p->info.core);
        if(!local || effective(local) >= effective(p)) adapt(e, peer, p->info.core);
    } else if(!remote) e->streak = 0;
    remote = peer->info.core != p->info.core;
    if(remote) mailbox_core(p->info.core)->remote_matches++;
    else mailbox_core(p->info.core)->local_matches++;
    call_t* t = alloc_call(p, true);
    t->ep = e;
    fund_call(t, ctx);
    accept_call(t, peer);
    t->waiting = true;
    publish_call(t);
    /* Return the node where the next reply-receive will consume it,
     * including after adaptive migration. proc_lock serializes both caches. */
    release_waiter_on(peer->mb_wait, &cpus[peer->info.core]);
    /* No user addresses are retained. Only the register-aware receiver
     * accepts this return convention. x0=1 distinguishes it from queued IO. */
    peer->ctx.gpr[0] = 1;
    peer->ctx.gpr[1] = t->token;
    peer->ctx.gpr[2] = p->info.pid;
    peer->ctx.gpr[3] = p->info.uuid;
    for(unsigned i=0; i<5; i++) peer->ctx.gpr[i+4] = ctx->gpr[i+3];
    ctx->gpr[0] = IPC_MSG_AGAIN;
    ctx->gpr[1] = t->token;
    p->mb_frame = EWOK_MB_REG_CALL;
    t->dispatched = ticks();
    perf.match_ticks += t->dispatched - start;
    mailbox_trace(p->info.core, IPC_TRACE_MATCH, start, t->dispatched);
    if(remote) {
        scheduling.remote_calls++;
        proc_mailbox_remote(peer, IPC_TRACE_REQUEST_WAKE);
        proc_block(ctx, p);
        if(p == get_current_proc()) p->mb_frame = 0;
    } else {
        perf.direct++;
        proc_mailbox_handoff(ctx, p, peer);
    }
}

static int reg_call(context_t* ctx, proc_t* p, uint32_t id) {
    uint64_t start = ticks();
    perf.attempts++;
    refresh_credit(p);
    charge(p);
    if(ctx->gpr[1] == EWOK_MB_REG_DONATE && (!p->mb_credit || p->mb_lent))
        return IPC_MSG_LIMIT;
    connection_t* c = connection(p, id);
    if(!c) return IPC_MSG_CLOSED;
    endpoint_t* e = c->ep;
    if(e->features) return IPC_MSG_DENIED;
    if(e->owner == p->space) return IPC_MSG_SELF;
    if(call_limit(p)) return IPC_MSG_LIMIT;
    proc_t* peer = e->count || p->mb_call.prev ? NULL :
        waiting_reader(e, p->info.core, &e->cursor);
    if(!peer) return enqueue_registers(ctx, p, e);
    proc_lock_enter();
    if(peer->info.core != p->info.core) perf.remote++;
    if(!ready_for_call(p, peer)) {
        proc_lock_leave();
        return enqueue_registers(ctx, p, e);
    }
    handoff_call(ctx, p, e, peer, start);
    proc_lock_leave();
    return 0;
}
#endif

#if defined(__aarch64__) && defined(KERNEL_SMP)
/* One acquire attempt only. Busy or lost reservation falls back without
 * waiting under a pin. No WFE waiters, so a release store is sufficient.
 * Use ARMv8.0 instructions directly to avoid libgcc outline-atomics calls. */
static inline bool rendezvous_try(endpoint_t* e) {
    unsigned busy;
    __asm__ volatile(
        "ldaxr %w0, [%1]\n"
        "cbnz %w0, 1f\n"
        "stxr %w0, %w2, [%1]\n"
        "b 2f\n"
        "1: clrex\n"
        "2:"
        : "=&r"(busy) : "r"(&e->rendezvous_lock), "r"(1u) : "memory");
    return !busy;
}

/* A short writer can finish before we would acquire the global lock.
 * Only register calls retry admission. Replies (also used by queued
 * clients) keep their single attempt. Before touching a task or endpoint,
 * each failed attempt leaves no pin and a closed gate costs a relaxed load.
 * Use the original SVC wait interval (including the first attempt) and
 * cap iterations too, since IRQs remain masked even if the clock stalls. */
__attribute__((cold, noinline))
static bool retry_shard_pin(unsigned core, uint64_t start) {
    uint64_t limit = mailbox_budget_hz() / 2000000; /* 0.5 us */
    for(unsigned i = 0; i < 64; i++) {
        if(_cpu_cores[core].need_resched ||
                (!(i & 3) && mailbox_clock() - start >= limit))
            break;
        if(kernel_try_pin(core)) return true;
    }
    return false;
}

/* Fast order: pin -> one endpoint -> proc_lock. The pin freezes handle
 * ownership and teardown. Endpoint locks protect queue selection
 * across independent readers. Ticket, waiter-list and scheduler mutations
 * share the same short commit under proc_lock, also taken by IRQ wakeups.
 * No upgrades: on a miss release everything before retrying the slow path. */
bool mailbox_try_shard(context_t* ctx, uint32_t op, uint32_t id, ewokos_addr_t arg,
                       uint64_t start, bool metered) {
    bool call = op == EWOK_MB_REG_CALL;
    bool combined = op == EWOK_MB_REG_REPLY_RECV;
    if(!call && !combined && op != EWOK_MB_REG_REPLY) return false;
    unsigned core = get_core_id();
    ipc_shard_stats_t* s = &cpus[core].shard;
    bool done = false;
    if(!kernel_try_pin(core) && (!call || !retry_shard_pin(core, start))) goto miss;
    proc_t* p = get_current_proc();
    if(!p || !p->space) goto leave;
    endpoint_t* e = NULL;
    proc_t* peer = NULL;
    unsigned cursor = 0;
    ipc_msg_result_t r = {ctx->gpr[2], arg};
    if(call) {
        connection_t* c = connection(p, id);
        if(!c || c->ep->owner == p->space || c->ep->features) goto leave;
        e = c->ep;
    } else if(combined) {
        e = owned(p, id);
        if(!e || e->features) goto leave;
    }
    if(e) {
        if(!rendezvous_try(e)) goto leave;
        if(e->count) goto unlock;
        if(call) {
            cursor = e->cursor;
            peer = waiting_reader(e, core, &cursor);
            if(!peer) goto unlock;
        }
    }
    proc_lock_enter();
    if(p->mb_wait || p->info.state != RUNNING ||
            (p->info.type == TASK_TYPE_PROC &&
             (p->space->interrupt.restore_pending || p->space->ipc_server.restore_pending ||
              p->space->interrupt.state == INTR_STATE_WORKING ||
              p->space->signal.working || p->space->ipc_server.working))) goto release;
    if(combined) {
        /* Never demand-page or break COW under shared admission. Snapshot
         * only a resident writable stack envelope. In particular a device
         * mapping must not be read speculatively before a possible miss. */
        if(arg < USER_STACK_BOTTOM || arg >= USER_STACK_TOP) goto release;
        if(!user_ptr_ok(p, arg, sizeof(ipc_envelope_t)) || !p->space->vm ||
                arg % PAGE_SIZE > PAGE_SIZE - sizeof(ipc_envelope_t)) goto release;
        page_table_entry_t* pte = get_page_table_entry(p->space->vm, arg - arg % PAGE_SIZE);
        if(!pte || pte->MemAttr != MT_NORMAL || pte->S2AP != AP_RW_RW || !pte->AF)
            goto release;
        /* Only these two fields are input to reply-receive. Keep byte
         * addressing for unaligned envelopes and validate the full
         * receive buffer above, even though we need only two words. */
        const uint8_t* src = (const uint8_t*)arg;
        __builtin_memcpy(&r.token, src + offsetof(ipc_envelope_t, reply), sizeof(r.token));
        __builtin_memcpy(&r.value, src + offsetof(ipc_envelope_t, msg.args[0]), sizeof(r.value));
    }
    call_t* t = NULL;
    if(call) {
        if(p->mb_call.prev || call_limit(p) || !ready_for_call(p, peer)) goto release;
    } else {
        t = *lookup(r.token);
        if(!t || !t->dispatched || t->status || t->receiver != p || t->packet ||
                (combined && (t->ep != e || !cpus[core].spare_waiters))) goto release;
    }
    uint64_t acquired = ticks();
    if(metered) proc_budget_lock_wait(false);
    mailbox_trace(core, IPC_TRACE_LOCK, start, acquired);
    done = true;
    if(call) {
        s->calls++;
        perf.attempts++;
        if(peer->info.core != core) perf.remote++;
        e->cursor = cursor;
        refresh_credit(p);
        charge(p);
        handoff_call(ctx, p, e, peer, acquired);
    } else {
        s->replies++;
        /* Under the pin and both locks, e is still owned, scalar and
         * empty. The envelope is already checked writable on a single
         * resident page. Reserve directly without repeating the handle
         * lookup and page walk in receive(). */
        int rc = combined ? park(p, e, 0, 0) : 0;
        if(!combined || rc == IPC_MSG_AGAIN)
            rc = commit_reply(ctx, p, combined, rc, r, t);
        if(p == get_current_proc()) {
            ctx->gpr[0] = rc;
            if(rc == IPC_MSG_AGAIN) {
                p->mb_frame = EWOK_MB_REG_RECV;
                proc_block(ctx, p);
                if(p == get_current_proc()) p->mb_frame = 0;
            }
        }
    }
release:
    proc_lock_leave();
unlock:
    if(e) __atomic_store_n(&e->rendezvous_lock, 0, __ATOMIC_RELEASE);
leave:
    kernel_unpin(core);
    if(done) return true;
miss:
    /* Only this CPU writes this field, even when admission is closed. */
    __atomic_store_n(&s->fallback, __atomic_load_n(&s->fallback, __ATOMIC_RELAXED) + 1,
                     __ATOMIC_RELAXED);
    return false;
}
#endif

void mailbox_syscall(context_t* ctx, uint32_t op, uint32_t handle, ewokos_addr_t arg) {
    proc_t* p = get_current_proc();
    /* Injected handlers share the interrupted task's wait state. Never
     * replace its registration or block a borrowed execution context. */
    if(p->info.type == TASK_TYPE_PROC &&
            (p->space->interrupt.state == INTR_STATE_WORKING ||
             p->space->signal.working || p->space->ipc_server.working)) {
        ctx->gpr[0] = IPC_MSG_BUSY;
        return;
    }
    forget_wait(p);
    if(op == EWOK_MB_SERVER_BIND || op == EWOK_MB_FOLLOW) {
        connection_t* c = op == EWOK_MB_FOLLOW ? connection(p, handle) : NULL;
        endpoint_t* e = op == EWOK_MB_SERVER_BIND ? owned(p, handle) : c ? c->ep : NULL;
        if(!e) { ctx->gpr[0] = IPC_MSG_CLOSED; return; }
        if(c && !e->preferred_plus_one) { ctx->gpr[0] = IPC_MSG_DENIED; return; }
        ewokos_addr_t core = c ? e->preferred_plus_one - 1 : arg;
        if(core >= CPU_MAX_CORES) { ctx->gpr[0] = IPC_MSG_INVALID; return; }
        proc_bind_core(ctx, core);
        if(p->info.core == core) {
            if(c) scheduling.follows++;
            else {
                e->adaptive_uuid = 0;
                e->preferred_plus_one = core + 1;
                scheduling.binds++;
            }
        }
        return;
    }
    int rc;
#ifdef __aarch64__
    if(op == EWOK_MB_REG_CALL || op == EWOK_MB_REG_DONATE) {
        rc = reg_call(ctx, p, handle);
        if(rc) ctx->gpr[0] = rc;
        return; /* success has switched ctx */
    }
    if(op == EWOK_MB_REG_REPLY)
        rc = reply(ctx, p, op, ctx->gpr[2], arg);
    else if(op == EWOK_MB_REG_REPLY_RECV)
        rc = reply(ctx, p, EWOK_MB_REPLY_RECEIVE, handle, arg);
    else if(op == EWOK_MB_REG_RECV)
        rc = receive(p, EWOK_MB_RECEIVE, handle, arg);
    else
#endif
        rc = dispatch(p, op, handle, arg);
    if(p != get_current_proc()) return; /* Direct reply replaced ctx. */
    ctx->gpr[0] = rc;
    /* A full queue returns AGAIN immediately. After successful publication
     * the caller wakes with success and collects only its original ticket. */
    if((!rc && op == EWOK_MB_REGION_CALL) ||
            (rc == IPC_MSG_AGAIN && !nonblocking_send(op) &&
             op != EWOK_MB_TRY_RECEIVE && op != EWOK_MB_TRY_WAIT)) {
        if(op == EWOK_MB_REG_RECV || op == EWOK_MB_REG_REPLY_RECV)
            p->mb_frame = EWOK_MB_REG_RECV;
        else if(op == EWOK_MB_PACKET_RECV || op == EWOK_MB_PACKET_REPLY_RECV)
            p->mb_frame = EWOK_MB_PACKET_RECV;
        proc_block(ctx, p);
        if(p == get_current_proc()) p->mb_frame = 0;
    }
}

/* Remove a cancelled, expired or orphaned queued call without disturbing FIFO order.
 * Accepted one-way notifications outlive their sender. */
static void remove_queued(call_t* t) {
    endpoint_t* e = t->ep;
    for(unsigned i = 0; i < e->count; i++) {
        if(e->queue[(e->head+i) % e->capacity].reply != t->token)
            continue;
        for(; i+1 < e->count; i++)
            e->queue[(e->head+i) % e->capacity] = e->queue[(e->head+i+1) % e->capacity];
        e->count--;
        wake(e, false, 0);
        break;
    }
}

void mailbox_cleanup(proc_t* task, bool whole_space) {
    forget_wait(task);
    for(unsigned core=0; core<CPU_MAX_CORES; core++) {
        for(call_t** link = &tickets[core].calls; *link; ) {
            call_t* t = *link;
            if(t->caller && (t->caller == task || (whole_space && t->caller->space == task->space))) {
                if(t->packet && t->receiver && t->loan) {
                    t->caller->mb_live--;
                    t->caller = NULL;
                    t->waiting = false;
                    link = &t->next;
                    continue;
                }
                if(t->status == 0 && !t->receiver)
                    remove_queued(t);
                t->waiting = false;
                drop_call(link);
            }
            else if(t->receiver == task || (whole_space && t->receiver && t->receiver->space == task->space))
                drop_call(link);
            else
                link = &t->next;
        }
    }
    task->mb_period = task->mb_credit = 0;
    if(!whole_space)
        return;
    px_cleanup(task->space);
    for(connection_t** c = &connections; *c; )
        if((*c)->owner == task->space)
            drop_connection(c);
        else
            c = &(*c)->next;
    for(endpoint_t** e = &endpoints; *e; )
        if((*e)->owner == task->space)
            close_endpoint(e);
        else
            e = &(*e)->next;
}
