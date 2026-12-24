/*
 * Userland compatibility for the small IPC-message subset used by the
 * Desktop 2 P15 resident shell on the unmodified EwokOS kernel.
 *
 * The upstream kernel has no SYS_IPC_MSG.  This file implements endpoint
 * naming, borrow/lend of SysV shared-memory buffers and scalar replies on
 * top of the existing SysV shm and process primitives.  Only the single
 * producer/consumer resident channel is needed and implemented here; the
 * wider packet/region/DMA surface keeps returning IPC_MSG_DENIED.
 */
#include <ewoksys/ipc_msg.h>
#include <ewoksys/ipc_buffer.h>
#include <ewoksys/proc.h>
#include <sys/shm.h>
#include <unistd.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>

#define MBX_KEY       ((key_t)0x4d425831)
#define MBX_MAGIC     0x4d425831u
#define MBX_ENDPOINTS 64
#define MBX_CONNS     64
#define MBX_REPLIES   64
#define MBX_QUEUE     16
#define MBX_BUFS      64

typedef struct {
    uint32_t type, opcode;
    uint64_t args[4];
} mbx_msg_t;

typedef struct {
    uint64_t token;
    uint32_t type, opcode;
    int32_t sender_pid;
    uint32_t sender_uuid;
} mbx_queue_t;

typedef struct {
    volatile int32_t used;
    volatile int32_t done;
    int32_t error;
    int32_t endpoint;
    uint32_t generation;
    int32_t shmid;
    uint32_t size, capacity, rights;
    int32_t server_pid;
    ewokos_addr_t server_addr;
    volatile uint64_t result;
} mbx_reply_t;

typedef struct {
    volatile int32_t used;
    int32_t endpoint;
    int32_t client_pid;
    uint32_t client_uuid;
} mbx_conn_t;

typedef struct {
    volatile int32_t used;
    int32_t owner_pid;
    uint32_t owner_uuid;
    uint32_t accepts;
    int32_t conns;
    char name[IPC_NAME_MAX];
    volatile uint32_t head, tail;
    mbx_queue_t queue[MBX_QUEUE];
} mbx_endpoint_t;

typedef struct {
    volatile uint32_t magic;
    volatile int32_t lock;
    volatile uint32_t next_generation;
    mbx_endpoint_t endpoints[MBX_ENDPOINTS];
    mbx_conn_t conns[MBX_CONNS];
    mbx_reply_t replies[MBX_REPLIES];
} mbx_state_t;

typedef struct {
    int used;
    int shmid;
    void* addr;
    uint32_t size, capacity, rights;
} mbx_buf_t;

static mbx_state_t* g_mbx;
static int g_mbx_shmid = -1;
static uint32_t g_buf_seq;
static mbx_buf_t g_bufs[MBX_BUFS];

static void mbx_lock(void) {
    while(__atomic_exchange_n(&g_mbx->lock, 1, __ATOMIC_ACQUIRE))
        usleep(50);
}

static void mbx_unlock(void) {
    __atomic_store_n(&g_mbx->lock, 0, __ATOMIC_RELEASE);
}

static int mbx_init(void) {
    if(g_mbx != NULL)
        return 0;
    int id = shmget(MBX_KEY, (int)sizeof(mbx_state_t), IPC_CREAT | IPC_EXCL | 0666);
    int created = id >= 0;
    if(!created)
        id = shmget(MBX_KEY, (int)sizeof(mbx_state_t), 0666);
    if(id < 0)
        return -1;
    void* p = shmat(id, NULL, 0);
    if(p == NULL || p == (void*)-1)
        return -1;
    mbx_state_t* st = (mbx_state_t*)p;
    if(created) {
        memset(st, 0, sizeof(*st));
        st->next_generation = 1;
        __atomic_store_n(&st->magic, MBX_MAGIC, __ATOMIC_RELEASE);
    } else {
        int ready = 0;
        for(int i = 0; i < 200000; i++) {
            if(__atomic_load_n(&st->magic, __ATOMIC_ACQUIRE) == MBX_MAGIC) {
                ready = 1;
                break;
            }
            usleep(50);
        }
        if(!ready) {
            shmdt(p);
            return -1;
        }
    }
    g_mbx_shmid = id;
    g_mbx = st;
    return 0;
}

static mbx_endpoint_t* endpoint_get(uint64_t handle) {
    if(handle == 0 || handle > MBX_ENDPOINTS)
        return NULL;
    mbx_endpoint_t* ep = &g_mbx->endpoints[handle - 1];
    return ep->used ? ep : NULL;
}

static mbx_conn_t* conn_get(uint64_t handle) {
    if(handle == 0 || handle > MBX_CONNS)
        return NULL;
    mbx_conn_t* c = &g_mbx->conns[handle - 1];
    return c->used ? c : NULL;
}

static int reply_index(uint64_t token, uint32_t* gen) {
    uint32_t low = (uint32_t)token;
    if(low == 0 || low > MBX_REPLIES)
        return -1;
    *gen = (uint32_t)(token >> 32);
    return (int)(low - 1);
}

static int create_endpoint(uint64_t handle, void* data) {
    uint64_t capacity = handle;
    (void)capacity;
    mbx_lock();
    for(int i = 0; i < MBX_ENDPOINTS; i++) {
        mbx_endpoint_t* ep = &g_mbx->endpoints[i];
        if(ep->used)
            continue;
        memset(ep, 0, sizeof(*ep));
        ep->used = 1;
        ep->owner_pid = getpid();
        ep->owner_uuid = proc_get_uuid(getpid());
        ep->accepts = (uint32_t)(uintptr_t)data;
        ep->head = ep->tail = 0;
        mbx_unlock();
        return i + 1;
    }
    mbx_unlock();
    return IPC_MSG_LIMIT;
}

static int publish_endpoint(uint64_t handle, void* data) {
    const char* name = (const char*)data;
    if(!name || !*name)
        return IPC_MSG_INVALID;
    mbx_lock();
    mbx_endpoint_t* ep = endpoint_get(handle);
    if(!ep) {
        mbx_unlock();
        return IPC_MSG_INVALID;
    }
    for(int i = 0; i < MBX_ENDPOINTS; i++) {
        mbx_endpoint_t* other = &g_mbx->endpoints[i];
        if(other != ep && other->used && !strcmp(other->name, name)) {
            mbx_unlock();
            return IPC_MSG_BUSY;
        }
    }
    memset(ep->name, 0, sizeof(ep->name));
    strncpy(ep->name, name, IPC_NAME_MAX - 1);
    mbx_unlock();
    return 0;
}

static int connect_endpoint(void* data) {
    const char* name = (const char*)data;
    if(!name || !*name)
        return IPC_MSG_INVALID;
    mbx_lock();
    mbx_endpoint_t* ep = NULL;
    for(int i = 0; i < MBX_ENDPOINTS; i++) {
        mbx_endpoint_t* it = &g_mbx->endpoints[i];
        if(it->used && it->name[0] && !strcmp(it->name, name)) {
            ep = it;
            break;
        }
    }
    if(!ep) {
        mbx_unlock();
        return IPC_MSG_CLOSED;
    }
    if(ep->accepts && getpid() != ep->owner_pid) {
        /* CREATE_EX's capabilities are not implemented userland; keep
         * ordinary endpoint access working. */
    }
    for(int i = 0; i < MBX_CONNS; i++) {
        mbx_conn_t* c = &g_mbx->conns[i];
        if(c->used)
            continue;
        memset(c, 0, sizeof(*c));
        c->used = 1;
        c->endpoint = (int)(ep - g_mbx->endpoints);
        c->client_pid = getpid();
        c->client_uuid = proc_get_uuid(c->client_pid);
        ep->conns++;
        mbx_unlock();
        return i + 1;
    }
    mbx_unlock();
    return IPC_MSG_LIMIT;
}

static int close_endpoint(uint64_t handle) {
    mbx_lock();
    mbx_endpoint_t* ep = endpoint_get(handle);
    if(!ep) {
        mbx_unlock();
        return IPC_MSG_INVALID;
    }
    int epi = (int)(ep - g_mbx->endpoints);
    while(ep->head != ep->tail) {
        mbx_queue_t* q = &ep->queue[ep->head % MBX_QUEUE];
        uint32_t gen = 0;
        int ri = reply_index(q->token, &gen);
        if(ri >= 0 && g_mbx->replies[ri].used &&
                g_mbx->replies[ri].generation == gen) {
            g_mbx->replies[ri].error = IPC_MSG_CLOSED;
            __atomic_store_n(&g_mbx->replies[ri].done, 1, __ATOMIC_RELEASE);
        }
        ep->head++;
    }
    for(int i = 0; i < MBX_REPLIES; i++) {
        mbx_reply_t* r = &g_mbx->replies[i];
        if(r->used && r->endpoint == epi && !r->done) {
            r->error = IPC_MSG_CLOSED;
            __atomic_store_n(&r->done, 1, __ATOMIC_RELEASE);
        }
    }
    ep->used = 0;
    ep->conns = 0;
    ep->name[0] = 0;
    mbx_unlock();
    return 0;
}

static int disconnect_conn(uint64_t handle) {
    mbx_lock();
    mbx_conn_t* c = conn_get(handle);
    if(!c) {
        mbx_unlock();
        return IPC_MSG_INVALID;
    }
    if(c->endpoint >= 0 && c->endpoint < MBX_ENDPOINTS &&
            g_mbx->endpoints[c->endpoint].used &&
            g_mbx->endpoints[c->endpoint].conns > 0)
        g_mbx->endpoints[c->endpoint].conns--;
    memset(c, 0, sizeof(*c));
    mbx_unlock();
    return 0;
}

static int lend_message(uint64_t handle, void* data) {
    if(!data)
        return IPC_MSG_INVALID;
    ipc_submit_t* req = (ipc_submit_t*)data;
    ipc_mem_t mem = (ipc_mem_t)req->env.msg.args[0];
    uint32_t rights = (uint32_t)req->env.msg.args[1];
    if(mem == 0 || mem > MBX_BUFS || !g_bufs[mem - 1].used)
        return IPC_MSG_INVALID;
    mbx_buf_t* b = &g_bufs[mem - 1];
    if(rights == 0)
        rights = b->rights;
    mbx_lock();
    mbx_conn_t* c = conn_get(handle);
    if(!c) {
        mbx_unlock();
        return IPC_MSG_INVALID;
    }
    if(c->endpoint < 0 || c->endpoint >= MBX_ENDPOINTS ||
            !g_mbx->endpoints[c->endpoint].used) {
        mbx_unlock();
        return IPC_MSG_CLOSED;
    }
    mbx_endpoint_t* ep = &g_mbx->endpoints[c->endpoint];
    if((uint32_t)(ep->tail - ep->head) >= MBX_QUEUE) {
        mbx_unlock();
        return IPC_MSG_AGAIN;
    }
    int ri = -1;
    for(int i = 0; i < MBX_REPLIES; i++) {
        if(!g_mbx->replies[i].used) {
            ri = i;
            break;
        }
    }
    if(ri < 0) {
        mbx_unlock();
        return IPC_MSG_LIMIT;
    }
    uint32_t gen = g_mbx->next_generation++;
    if(!gen)
        gen = g_mbx->next_generation++;
    mbx_reply_t* r = &g_mbx->replies[ri];
    memset(r, 0, sizeof(*r));
    r->used = 1;
    r->done = 0;
    r->error = 0;
    r->endpoint = c->endpoint;
    r->generation = gen;
    r->shmid = b->shmid;
    r->size = b->size;
    r->capacity = b->capacity;
    r->rights = rights;
    r->server_pid = 0;
    r->server_addr = 0;
    uint64_t token = ((uint64_t)gen << 32) | (uint32_t)(ri + 1);
    mbx_queue_t* q = &ep->queue[ep->tail % MBX_QUEUE];
    q->token = token;
    q->type = (rights & IPC_BUFFER_WRITE) ? IPC_MSG_BORROW_MUT : IPC_MSG_BORROW;
    q->opcode = req->env.msg.opcode;
    q->sender_pid = c->client_pid;
    q->sender_uuid = c->client_uuid;
    ep->tail++;
    req->env.reply = token;
    mbx_unlock();
    return 0;
}

static int try_receive(uint64_t handle, void* data) {
    ipc_envelope_t* env = (ipc_envelope_t*)data;
    if(!env)
        return IPC_MSG_INVALID;
    mbx_lock();
    mbx_endpoint_t* ep = endpoint_get(handle);
    if(!ep) {
        mbx_unlock();
        return IPC_MSG_INVALID;
    }
    if(ep->head == ep->tail) {
        mbx_unlock();
        return IPC_MSG_AGAIN;
    }
    mbx_queue_t q = ep->queue[ep->head % MBX_QUEUE];
    ep->head++;
    uint32_t gen = 0;
    int ri = reply_index(q.token, &gen);
    if(ri < 0 || !g_mbx->replies[ri].used ||
            g_mbx->replies[ri].generation != gen) {
        /* Client vanished before delivery. */
        mbx_unlock();
        memset(env, 0, sizeof(*env));
        env->msg.type = q.type;
        env->msg.opcode = q.opcode;
        return IPC_MSG_CLOSED;
    }
    mbx_reply_t* r = &g_mbx->replies[ri];
    int shmid = r->shmid;
    uint32_t size = r->size;
    uint32_t capacity = r->capacity;
    uint32_t rights = r->rights;
    r->server_pid = getpid();
    mbx_unlock();

    void* addr = NULL;
    if(shmid >= 0) {
        addr = shmat(shmid, NULL, 0);
        if(addr == NULL || addr == (void*)-1) {
            mbx_lock();
            if(g_mbx->replies[ri].used && g_mbx->replies[ri].generation == gen) {
                g_mbx->replies[ri].error = IPC_MSG_INVALID;
                __atomic_store_n(&g_mbx->replies[ri].done, 1, __ATOMIC_RELEASE);
            }
            mbx_unlock();
            return IPC_MSG_INVALID;
        }
    }

    memset(env, 0, sizeof(*env));
    env->msg.type = q.type;
    env->msg.opcode = q.opcode;
    if(q.type == IPC_MSG_BORROW || q.type == IPC_MSG_BORROW_MUT) {
        env->msg.args[0] = (ewokos_addr_t)addr;
        env->msg.args[1] = size;
        env->msg.args[2] = capacity;
        env->msg.args[3] = rights;
    }
    env->reply = q.token;
    env->sender_pid = q.sender_pid;
    env->sender_uuid = q.sender_uuid;

    mbx_lock();
    if(g_mbx->replies[ri].used && g_mbx->replies[ri].generation == gen)
        g_mbx->replies[ri].server_addr = (ewokos_addr_t)addr;
    mbx_unlock();
    return 0;
}

static int reply_message(uint64_t handle, void* data) {
    uint32_t gen = 0;
    int ri = reply_index(handle, &gen);
    if(ri < 0)
        return IPC_MSG_INVALID;
    ewokos_addr_t addr = 0;
    int detach = 0;
    mbx_lock();
    mbx_reply_t* r = &g_mbx->replies[ri];
    if(!r->used || r->generation != gen) {
        mbx_unlock();
        return IPC_MSG_INVALID;
    }
    addr = r->server_addr;
    if(addr && r->server_pid == getpid()) {
        detach = 1;
        r->server_addr = 0;
    }
    r->result = (uint64_t)(uintptr_t)data;
    r->error = 0;
    __atomic_store_n(&r->done, 1, __ATOMIC_RELEASE);
    mbx_unlock();
    if(detach)
        shmdt((void*)addr);
    return 0;
}

static int wait_reply(uint64_t token, uint64_t* result) {
    uint32_t gen = 0;
    int ri = reply_index(token, &gen);
    if(ri < 0)
        return IPC_MSG_INVALID;
    for(;;) {
        mbx_lock();
        mbx_reply_t* r = &g_mbx->replies[ri];
        if(!r->used || r->generation != gen) {
            mbx_unlock();
            return IPC_MSG_CLOSED;
        }
        if(__atomic_load_n(&r->done, __ATOMIC_ACQUIRE)) {
            int err = r->error;
            uint64_t value = r->result;
            r->used = 0;
            mbx_unlock();
            if(err)
                return err;
            if(result)
                *result = value;
            return 0;
        }
        mbx_unlock();
        usleep(1000);
    }
}

int mbx_user_call(uint32_t op, uint64_t handle, void* data) {
    if(mbx_init() != 0)
        return IPC_MSG_NOMEM;
    switch(op) {
    case EWOK_MB_CREATE:
    case EWOK_MB_CREATE_EX:
        return create_endpoint(handle, data);
    case EWOK_MB_PUBLISH:
        return publish_endpoint(handle, data);
    case EWOK_MB_CONNECT:
        return connect_endpoint(data);
    case EWOK_MB_DISCONNECT:
        return disconnect_conn(handle);
    case EWOK_MB_CLOSE:
        return close_endpoint(handle);
    case EWOK_MB_LEND:
    case EWOK_MB_LEND_ASYNC:
        return lend_message(handle, data);
    case EWOK_MB_TRY_RECEIVE:
        return try_receive(handle, data);
    case EWOK_MB_RECEIVE: {
        ipc_envelope_t* env = (ipc_envelope_t*)data;
        for(;;) {
            int rc = try_receive(handle, env);
            if(rc != IPC_MSG_AGAIN)
                return rc;
            usleep(1000);
        }
    }
    case EWOK_MB_WAIT_UNTIL:
    case EWOK_MB_WAIT: {
        ipc_timed_wait_t* req = (ipc_timed_wait_t*)data;
        uint64_t value = 0;
        int rc = wait_reply(req ? req->result.token : 0, &value);
        if(rc == 0 && req)
            req->result.value = value;
        return rc;
    }
    case EWOK_MB_REG_REPLY:
    case EWOK_MB_REPLY:
        return reply_message(handle, data);
    default:
        return IPC_MSG_DENIED;
    }
}

int mbx_user_buffer_alloc(size_t size, ipc_buffer_t* out) {
    if(!out || !size || size > IPC_BUFFER_MAX_SIZE)
        return IPC_MSG_INVALID;
    int ps = getpagesize();
    if(ps <= 0)
        ps = 4096;
    uint32_t capacity = (uint32_t)(((size + (size_t)ps - 1) / (size_t)ps) * (size_t)ps);
    int slot = -1;
    for(int i = 0; i < MBX_BUFS; i++) {
        if(!g_bufs[i].used) {
            slot = i;
            break;
        }
    }
    if(slot < 0)
        return IPC_MSG_LIMIT;
    /* Session buffers must be attachable by the compositor parent as
     * well, so use a keyed 0666 segment rather than IPC_PRIVATE (which
     * the kernel restricts to the owner's descendants). */
    int shmid = -1;
    for(int tries = 0; tries < 32; tries++) {
        uint32_t seq = ++g_buf_seq;
        key_t key = (key_t)(0x4c000000u |
                (((uint32_t)getpid() & 0xffffu) << 8) | (seq & 0xffu));
        shmid = shmget(key, (int)capacity, IPC_CREAT | IPC_EXCL | 0666);
        if(shmid >= 0)
            break;
    }
    if(shmid < 0)
        return IPC_MSG_NOMEM;
    void* addr = shmat(shmid, NULL, 0);
    if(addr == NULL || addr == (void*)-1)
        return IPC_MSG_NOMEM;
    memset(addr, 0, capacity);
    mbx_buf_t* b = &g_bufs[slot];
    b->used = 1;
    b->shmid = shmid;
    b->addr = addr;
    b->size = (uint32_t)size;
    b->capacity = capacity;
    b->rights = IPC_BUFFER_RW;
    out->addr = addr;
    out->handle = (ipc_mem_t)(slot + 1);
    out->size = (uint32_t)size;
    out->capacity = capacity;
    out->rights = IPC_BUFFER_RW;
    out->map_refs = 1;
    return 0;
}

int mbx_user_buffer_free(ipc_mem_t handle) {
    if(handle == 0 || handle > MBX_BUFS || !g_bufs[handle - 1].used)
        return IPC_MSG_INVALID;
    mbx_buf_t* b = &g_bufs[handle - 1];
    if(b->addr)
        shmdt(b->addr);
    memset(b, 0, sizeof(*b));
    return 0;
}

int mbx_user_buffer_info(ipc_mem_t handle, ipc_buffer_t* out) {
    if(!out || handle == 0 || handle > MBX_BUFS || !g_bufs[handle - 1].used)
        return IPC_MSG_INVALID;
    mbx_buf_t* b = &g_bufs[handle - 1];
    out->addr = b->addr;
    out->handle = handle;
    out->size = b->size;
    out->capacity = b->capacity;
    out->rights = b->rights;
    out->map_refs = 1;
    return 0;
}
