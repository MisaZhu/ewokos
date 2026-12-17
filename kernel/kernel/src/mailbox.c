#include <kernel/posix_ipc.h>
#include <kernel/mailbox.h>
#include <kernel/cap.h>
#include <mm/ipc_buffer.h>
#include <kernel/kernel.h>
#include <ipc_msg.h>
#include <mm/kmalloc.h>
#include <kstring.h>
#include <stddef.h>

/* All mutations, including exit/exec, run under kernel_lock. No user pointer
 * survives a syscall. Handles are never recycled during a boot. */
#define MAX_ENDPOINTS 64
#define MAX_CALLS 512
#define MAX_CONNECTIONS 64 /* per address space */

typedef struct endpoint {
    struct endpoint* next;
    proc_space_t* owner;
    uint32_t id, capacity, head, count, accepts;
    uint32_t features;
    int32_t pid;
    char name[IPC_NAME_MAX];
    ipc_envelope_t queue[];
} endpoint_t;

typedef struct connection {
    struct connection* next;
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
    px_key_t keys[];
} waiter_t;

typedef struct call {
    struct call* next;
    proc_t* caller;
    proc_t* receiver;
    endpoint_t* ep;
    ipc_reply_t token;
    ewokos_addr_t value;
    uint64_t deadline;
    bool waiting, cancel_requested;
    struct ipc_mem_object* loan; /* exclusive until the first terminal transition */
    /* Byte storage avoids imposing cap_t's 16-byte alignment on kmalloc. */
    unsigned char grant[sizeof(cap_t)];
    ipc_packet_t* packet;
    int status; /* 0 pending, 1 replied, negative IPC_MSG_* failure */
} call_t;

static ipc_packet_stats_t stats;
static endpoint_t* endpoints;
static connection_t* connections;
static waiter_t* waiters;
static call_t* calls;
static uint32_t last_handle;
static ipc_reply_t last_token;
static void remove_queued(call_t* t);
static void finish(call_t* t, int error, ewokos_addr_t value);

/* Lower bound, not a second ownership list. Early completion may leave a
 * stale minimum, costing at most one extra scan when that time arrives. */
static uint64_t next_deadline;

static void track(uint64_t deadline) {
    if(deadline && (!next_deadline || deadline < next_deadline))
        next_deadline = deadline;
}

static endpoint_t* owned(proc_t* p, uint32_t id) {
    for(endpoint_t* e = endpoints; e; e = e->next)
        if(e->id == id && e->owner == p->space)
            return e;
    return NULL;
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
        connection_t* c = connections;
        while(c && !(c->owner == p->space && c->ep == e && c->id == req.conn))
            c = c->next;
        int rc = c ? (int)c->id : connect_endpoint(p, e);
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
static void wake(endpoint_t* ep, bool readers, uint32_t conn) {
    waiter_t** link = &waiters;
    while(*link) {
        waiter_t* w = *link;
        if(w->ep != ep || (w->conn == 0) != readers || (conn && w->conn != conn)) {
            link = &w->next;
            continue;
        }
        *link = w->next;
        proc_wakeup(w->task);
        kfree(w);
    }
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
        *link = w->next;
        proc_wakeup(w->task);
        kfree(w);
    }
}

static void forget_wait(proc_t* task) {
    for(waiter_t** link = &waiters; *link; link = &(*link)->next) {
        waiter_t* w = *link;
        if(w->task == task) {
            *link = w->next;
            kfree(w);
            return;
        }
    }
}

static int park(proc_t* p, endpoint_t* ep, uint32_t conn, uint64_t deadline) {
    waiter_t* w = kmalloc(sizeof(*w));
    if(!w)
        return IPC_MSG_NOMEM;
    *w = (waiter_t){waiters, p, ep, deadline, conn, 0};
    track(deadline);
    waiters = w;
    return IPC_MSG_AGAIN;
}

static void drop_connection(connection_t** link) {
    connection_t* c = *link;
    *link = c->next;
    wake(c->ep, false, c->id);
    kfree(c);
}

static void drop_call(call_t** link) {
    call_t* call = *link;
    *link = call->next;
    /* Cancellation, endpoint teardown, exec and either task exiting. */
    ipc_loan_end(&call->loan);
    if(call->waiting)
        proc_wakeup(call->caller);
    if(call->packet)
        kfree(call->packet);
    mailbox_event(PX_TICKET, call->token, PX_READ, NULL);
    kfree(call);
}

static void close_endpoint(endpoint_t** link) {
    endpoint_t* e = *link;
    *link = e->next;
    wake(e, true, 0);
    for(connection_t** c = &connections; *c; )
        if((*c)->ep == e)
            drop_connection(c);
        else
            c = &(*c)->next;
    for(call_t** t = &calls; *t; )
        if((*t)->ep == e && (*t)->packet && (*t)->receiver && (*t)->loan) {
            (*t)->ep = NULL; /* receiver still owns a live view */
            t = &(*t)->next;
        }
        else if((*t)->ep == e)
            drop_call(t);
        else
            t = &(*t)->next;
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
    return op == EWOK_MB_PACKET || op == EWOK_MB_TRY_SEND || op == EWOK_MB_ASYNC || op == EWOK_MB_LEND_ASYNC ||
        op == EWOK_MB_MOVE_ASYNC || op == EWOK_MB_GRANT_ASYNC;
}

static int send_message(proc_t* p, uint32_t op, uint32_t id, ewokos_addr_t arg) {
    connection_t* c = connections;
    while(c && (c->owner != p->space || c->id != id))
        c = c->next;
    if(!c)
        return IPC_MSG_CLOSED;
    endpoint_t* e = c->ep;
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
            (call && !user_write_ok(p, arg, sizeof(ipc_envelope_t))))
        return IPC_MSG_INVALID;

    uint64_t deadline = 0;
    if(timed) {
        memcpy(&deadline, (void*)(arg + offsetof(ipc_submit_t, deadline)), sizeof(deadline));
        if(deadline && deadline <= _kernel_info.uptime_usec)
            return IPC_MSG_TIMEOUT;
    }
    if(call) {
        unsigned local = 0, total = 0;
        for(call_t* t = calls; t; t = t->next) {
            total++;
            if(t->caller == p)
                local++;
        }
        if(local >= IPC_TICKET_MAX || total >= MAX_CALLS || last_token == ~(ipc_reply_t)0)
            return IPC_MSG_LIMIT;
    }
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
    if(call) {
        call_t* t = kmalloc(sizeof(*t));
        if(!t)
            return IPC_MSG_NOMEM;
        env.reply = ++last_token;
        *t = (call_t){.next = calls, .caller = p, .ep = e,
            .token = env.reply, .deadline = deadline};
        if(packet) {
            ipc_packet_t* q = kmalloc(sizeof(*q));
            if(!q) {
                kfree(t);
                return IPC_MSG_NOMEM;
            }
            memcpy(q, (void*)arg, sizeof(*q));
            int rc = 0;
            if(q->length > IPC_INLINE_MAX || (!q->handle && q->rights))
                rc = IPC_MSG_INVALID;
            else if(q->handle) {
                env.msg.args[0] = q->handle;
                env.msg.args[1] = q->rights;
                rc = ipc_loan_begin(p->space, &env.msg, arg, sizeof(*q), &t->loan);
            }
            else
                env.msg.type = IPC_MSG_INLINE;
            if(rc) {
                kfree(q);
                kfree(t);
                return rc;
            }
            q->handle = 0;
            q->result = 0;
            q->deadline = deadline;
            memset(q->data + q->length, 0, IPC_INLINE_MAX - q->length);
            stats.submitted++;
            if(t->loan)
                stats.borrowed++;
            t->packet = q;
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
                kfree(t);
                return rc;
            }
        }
        calls = t;
        track(deadline);
        memcpy((void*)arg, &env, sizeof(env));
    }
    e->queue[(e->head + e->count) % e->capacity] = env;
    e->count++;
    wake(e, true, 0);
    mailbox_event(PX_ENDPOINT, e->id, PX_READ, NULL);
    return 0;
}

static void pop(endpoint_t* e) {
    e->head = (e->head + 1) % e->capacity;
    e->count--;
    wake(e, false, 0);
}

static call_t** lookup(ipc_ticket_t token) {
    call_t** link = &calls;
    while(*link && (*link)->token != token)
        link = &(*link)->next;
    return link;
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
            memcpy((void*)arg, t->packet, sizeof(*t->packet));
        }
        if(transfer) {
            env->reply = 0;
            finish(t, 0, 0);
        }
        else
            t->receiver = p;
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
    t->status = error ? error : 1;
    t->value = value;
    t->ep = NULL;
    t->receiver = NULL;
    t->deadline = 0;
    mailbox_event(PX_TICKET, t->token, PX_READ, NULL);
    if(t->waiting) {
        t->waiting = false;
        proc_wakeup(t->caller);
    }
}

/* Boot CPU timer, serialized with delivery, cancellation and teardown. */
void mailbox_tick(uint64_t now) {
    if(!next_deadline || now < next_deadline)
        return;
    next_deadline = 0;
    for(call_t* t = calls; t; t = t->next) {
        if(t->deadline && t->deadline <= now)
            finish(t, IPC_MSG_TIMEOUT, 0);
        else
            track(t->deadline);
    }
    for(waiter_t** link = &waiters; *link; ) {
        waiter_t* w = *link;
        if(w->deadline && w->deadline <= now) {
            *link = w->next;
            proc_wakeup(w->task); /* retry rechecks the absolute deadline */
            kfree(w);
        }
        else {
            track(w->deadline);
            link = &w->next;
        }
    }
}

static int reply(proc_t* p, uint32_t op, uint32_t id, ewokos_addr_t arg) {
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

    /* Reserve the next delivery or waiter before committing the reply.
     * Both are atomic to peers. AGAIN means reply committed, retry only
     * RECEIVE. An allocation failure leaves the original token usable. */
    int rc = 0;
    if(combined) {
        rc = receive(p, EWOK_MB_RECEIVE, id, arg);
        if(rc != 0 && rc != IPC_MSG_AGAIN)
            return rc;
    }
    finish(t, 0, r.value);
    return rc;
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
    if(op == EWOK_MB_PACKET_REPLY) {
        if(t->receiver != p)
            return IPC_MSG_DENIED;
        uint32_t len;
        memcpy(&len, (void*)(arg + offsetof(ipc_packet_t, length)), sizeof(len));
        if(len > IPC_INLINE_MAX)
            return IPC_MSG_INVALID;
        ipc_packet_t* q = t->packet;
        memset(q, 0, sizeof(*q));
        q->length = len;
        memcpy(&q->result, (void*)(arg + offsetof(ipc_packet_t, result)), sizeof(q->result));
        memcpy(q->data, (void*)(arg + offsetof(ipc_packet_t, data)), len);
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
        memcpy((void*)arg, t->packet, sizeof(ipc_packet_t));
    drop_call(link);
    return rc;
}

static int subscribe(proc_t* p, uint64_t deadline, const px_key_t* keys, unsigned count) {
    waiter_t* w = kmalloc(sizeof(*w) + count*sizeof(*keys));
    if(!w) return IPC_MSG_NOMEM;
    *w = (waiter_t){waiters, p, NULL, deadline, 0, count};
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
    track(deadline);
    waiters = w;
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
        return reply(p, op, id, arg);
    default:
        return IPC_MSG_INVALID;
    }
}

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
    int rc = dispatch(p, op, handle, arg);
    ctx->gpr[0] = rc;
    /* proc_block may switch ctx to another task. Do not touch it afterwards. */
    if(rc == IPC_MSG_AGAIN && !nonblocking_send(op) &&
            op != EWOK_MB_TRY_RECEIVE && op != EWOK_MB_TRY_WAIT)
        proc_block(ctx, p);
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
    for(call_t** link = &calls; *link; ) {
        call_t* t = *link;
        if(t->caller && (t->caller == task || (whole_space && t->caller->space == task->space))) {
            if(t->packet && t->receiver && t->loan) {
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
