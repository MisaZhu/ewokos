#pragma once
#include "resident-api.h"
#include <ewoksys/proc.h>
#include <ewoksys/klog.h>
#include <sys/shm.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>

/*
 * Private resident-shell mailbox implemented by the compositor and the
 * resident wlnsh worker on existing EwokOS primitives (keyed SysV shared
 * memory + polling).  Keeping it in the application layer avoids adding
 * a libc compatibility backend for the unavailable SYS_IPC_MSG surface.
 */
#define RES_NAME_MAX  32
#define RES_BUFFER_MAX (16u * 1024u * 1024u)
#define RES_BUFFER_RW 3u
#define RES_IPC_KEY   ((key_t)0x52535031)
#define RES_IPC_MAGIC 0x52535031u
#define RES_EP_MAX    32
#define RES_CONN_MAX  64
#define RES_REPLY_MAX 64
#define RES_QUEUE_MAX 16
#define RES_BUF_MAX   64

enum { RES_MSG_BORROW = 3, RES_MSG_BORROW_MUT = 4 };
enum { RES_MSG_AGAIN = -11, RES_MSG_INVALID = -2, RES_MSG_CLOSED = -3,
       RES_MSG_NOMEM = -4, RES_MSG_BUSY = -5, RES_MSG_DENIED = -6,
       RES_MSG_LIMIT = -7, RES_MSG_TIMEOUT = -9 };

typedef uint32_t res_conn_t;
typedef uint32_t res_endpoint_t;
typedef uint64_t res_reply_t;

typedef struct {
    uint32_t type, opcode;
    uint64_t args[4];
} res_msg_t;

typedef struct {
    res_msg_t msg;
    res_reply_t reply;
    int32_t sender_pid;
    uint32_t sender_uuid;
} res_env_t;

typedef struct {
    void* addr;
    uint32_t handle;
    uint32_t size;
    uint32_t capacity;
    uint32_t rights;
} res_buffer_t;

typedef struct {
    res_reply_t token;
    uint32_t type, opcode;
    int32_t sender_pid;
    uint32_t sender_uuid;
} res_queue_t;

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
} res_reply_slot_t;

typedef struct {
    volatile int32_t used;
    int32_t endpoint;
    int32_t client_pid;
    uint32_t client_uuid;
} res_conn_slot_t;

typedef struct {
    volatile int32_t used;
    int32_t owner_pid;
    uint32_t owner_uuid;
    char name[RES_NAME_MAX];
    volatile uint32_t head, tail;
    res_queue_t queue[RES_QUEUE_MAX];
} res_endpoint_slot_t;

typedef struct {
    volatile uint32_t magic;
    volatile int32_t lock;
    volatile uint32_t next_generation;
    res_endpoint_slot_t endpoints[RES_EP_MAX];
    res_conn_slot_t conns[RES_CONN_MAX];
    res_reply_slot_t replies[RES_REPLY_MAX];
} res_state_t;

typedef struct {
    int used;
    int shmid;
    void* addr;
    uint32_t size, capacity, rights;
} res_buf_t;

static res_state_t* res_state;
static int res_state_shmid = -1;
static uint32_t res_buf_seq;
static res_buf_t res_bufs[RES_BUF_MAX];

static inline void res_lock(void) {
    while(__atomic_exchange_n(&res_state->lock, 1, __ATOMIC_ACQUIRE))
        usleep(50);
}

static inline void res_unlock(void) {
    __atomic_store_n(&res_state->lock, 0, __ATOMIC_RELEASE);
}

static inline int res_ipc_init(void) {
    if(res_state != NULL)
        return 0;
    key_t key = RES_IPC_KEY;
    int id = shmget(key, (int)sizeof(res_state_t), IPC_CREAT | IPC_EXCL | 0666);
    int created = id >= 0;
    if(!created)
        id = shmget(key, (int)sizeof(res_state_t), 0666);
    if(id < 0)
        return -1;
    void* p = shmat(id, NULL, 0);
    if(p == NULL || p == (void*)-1)
        return -1;
    res_state_t* st = (res_state_t*)p;
    if(created) {
        memset(st, 0, sizeof(*st));
        st->next_generation = 1;
        __atomic_store_n(&st->magic, RES_IPC_MAGIC, __ATOMIC_RELEASE);
    } else {
        int ok = 0;
        for(int i = 0; i < 200000; i++) {
            if(__atomic_load_n(&st->magic, __ATOMIC_ACQUIRE) == RES_IPC_MAGIC) {
                ok = 1;
                break;
            }
            usleep(50);
        }
        if(!ok) {
            shmdt(p);
            return -1;
        }
    }
    res_state_shmid = id;
    res_state = st;
    return 0;
}

static inline res_endpoint_slot_t* res_ep_get(uint32_t handle) {
    if(handle == 0 || handle > RES_EP_MAX)
        return NULL;
    res_endpoint_slot_t* ep = &res_state->endpoints[handle - 1];
    return ep->used ? ep : NULL;
}

static inline res_conn_slot_t* res_conn_get(uint32_t handle) {
    if(handle == 0 || handle > RES_CONN_MAX)
        return NULL;
    res_conn_slot_t* c = &res_state->conns[handle - 1];
    return c->used ? c : NULL;
}

static inline int res_reply_index(res_reply_t token, uint32_t* gen) {
    uint32_t low = (uint32_t)token;
    if(low == 0 || low > RES_REPLY_MAX)
        return -1;
    *gen = (uint32_t)(token >> 32);
    return (int)(low - 1);
}

static inline int res_endpoint_create(uint32_t capacity, uint32_t* endpoint) {
    (void)capacity;
    if(!endpoint || res_ipc_init() != 0)
        return RES_MSG_NOMEM;
    res_lock();
    for(int i = 0; i < RES_EP_MAX; i++) {
        res_endpoint_slot_t* ep = &res_state->endpoints[i];
        if(ep->used)
            continue;
        memset(ep, 0, sizeof(*ep));
        ep->used = 1;
        ep->owner_pid = getpid();
        ep->owner_uuid = proc_get_uuid(getpid());
        res_unlock();
        *endpoint = (uint32_t)(i + 1);
        return 0;
    }
    res_unlock();
    return RES_MSG_LIMIT;
}

static inline int res_publish(uint32_t endpoint, const char* name) {
    if(!name || !*name || res_ipc_init() != 0)
        return RES_MSG_INVALID;
    res_lock();
    res_endpoint_slot_t* ep = res_ep_get(endpoint);
    if(!ep) {
        res_unlock();
        return RES_MSG_INVALID;
    }
    for(int i = 0; i < RES_EP_MAX; i++) {
        res_endpoint_slot_t* other = &res_state->endpoints[i];
        if(other != ep && other->used && !strcmp(other->name, name)) {
            res_unlock();
            return RES_MSG_BUSY;
        }
    }
    memset(ep->name, 0, sizeof(ep->name));
    strncpy(ep->name, name, RES_NAME_MAX - 1);
    res_unlock();
    return 0;
}

static inline int res_endpoint_close(uint32_t endpoint) {
    if(res_ipc_init() != 0)
        return RES_MSG_NOMEM;
    res_lock();
    res_endpoint_slot_t* ep = res_ep_get(endpoint);
    if(!ep) {
        res_unlock();
        return RES_MSG_INVALID;
    }
    int epi = (int)(ep - res_state->endpoints);
    while(ep->head != ep->tail) {
        res_queue_t* q = &ep->queue[ep->head % RES_QUEUE_MAX];
        uint32_t gen = 0;
        int ri = res_reply_index(q->token, &gen);
        if(ri >= 0 && res_state->replies[ri].used &&
                res_state->replies[ri].generation == gen) {
            res_state->replies[ri].error = RES_MSG_CLOSED;
            __atomic_store_n(&res_state->replies[ri].done, 1, __ATOMIC_RELEASE);
        }
        ep->head++;
    }
    for(int i = 0; i < RES_REPLY_MAX; i++) {
        res_reply_slot_t* r = &res_state->replies[i];
        if(r->used && r->endpoint == epi && !r->done) {
            r->error = RES_MSG_CLOSED;
            __atomic_store_n(&r->done, 1, __ATOMIC_RELEASE);
        }
    }
    ep->used = 0;
    ep->name[0] = 0;
    res_unlock();
    return 0;
}

static inline int res_connect(const char* name, uint32_t* conn) {
    if(!name || !*name || !conn || res_ipc_init() != 0)
        return RES_MSG_INVALID;
    res_lock();
    res_endpoint_slot_t* ep = NULL;
    for(int i = 0; i < RES_EP_MAX; i++) {
        res_endpoint_slot_t* it = &res_state->endpoints[i];
        if(it->used && it->name[0] && !strcmp(it->name, name)) {
            ep = it;
            break;
        }
    }
    if(!ep) {
        res_unlock();
        return RES_MSG_CLOSED;
    }
    for(int i = 0; i < RES_CONN_MAX; i++) {
        res_conn_slot_t* c = &res_state->conns[i];
        if(c->used)
            continue;
        memset(c, 0, sizeof(*c));
        c->used = 1;
        c->endpoint = (int)(ep - res_state->endpoints);
        c->client_pid = getpid();
        c->client_uuid = proc_get_uuid(c->client_pid);
        res_unlock();
        *conn = (uint32_t)(i + 1);
        return 0;
    }
    res_unlock();
    return RES_MSG_LIMIT;
}

static inline int res_disconnect(uint32_t conn) {
    if(res_ipc_init() != 0)
        return RES_MSG_NOMEM;
    res_lock();
    res_conn_slot_t* c = res_conn_get(conn);
    if(!c) {
        res_unlock();
        return RES_MSG_INVALID;
    }
    memset(c, 0, sizeof(*c));
    res_unlock();
    return 0;
}

static inline int res_buffer_alloc(size_t size, res_buffer_t* out) {
    if(!out || !size || size > RES_BUFFER_MAX)
        return RES_MSG_INVALID;
    int ps = getpagesize();
    if(ps <= 0)
        ps = 4096;
    uint32_t capacity = (uint32_t)(((size + (size_t)ps - 1) / (size_t)ps) * (size_t)ps);
    int slot = -1;
    for(int i = 0; i < RES_BUF_MAX; i++) {
        if(!res_bufs[i].used) {
            slot = i;
            break;
        }
    }
    if(slot < 0)
        return RES_MSG_LIMIT;
    int shmid = -1;
    for(int tries = 0; tries < 32; tries++) {
        uint32_t seq = ++res_buf_seq;
        key_t key = (key_t)(0x4c000000u |
                (((uint32_t)getpid() & 0xffffu) << 8) | (seq & 0xffu));
        shmid = shmget(key, (int)capacity, IPC_CREAT | IPC_EXCL | 0666);
        if(shmid >= 0)
            break;
    }
    if(shmid < 0)
        return RES_MSG_NOMEM;
    void* addr = shmat(shmid, NULL, 0);
    if(addr == NULL || addr == (void*)-1)
        return RES_MSG_NOMEM;
    memset(addr, 0, capacity);
    res_buf_t* b = &res_bufs[slot];
    b->used = 1;
    b->shmid = shmid;
    b->addr = addr;
    b->size = (uint32_t)size;
    b->capacity = capacity;
    b->rights = RES_BUFFER_RW;
    out->addr = addr;
    out->handle = (uint32_t)(slot + 1);
    out->size = (uint32_t)size;
    out->capacity = capacity;
    out->rights = RES_BUFFER_RW;
    return 0;
}

static inline int res_buffer_free(uint32_t handle) {
    if(handle == 0 || handle > RES_BUF_MAX || !res_bufs[handle - 1].used)
        return RES_MSG_INVALID;
    res_buf_t* b = &res_bufs[handle - 1];
    if(b->addr)
        shmdt(b->addr);
    memset(b, 0, sizeof(*b));
    return 0;
}

static inline int res_lend_mut(uint32_t conn, uint32_t opcode, uint32_t handle,
        uint64_t deadline, uint64_t* result) {
    (void)deadline;
    if(res_ipc_init() != 0)
        return RES_MSG_NOMEM;
    if(handle == 0 || handle > RES_BUF_MAX || !res_bufs[handle - 1].used)
        return RES_MSG_INVALID;
    res_buf_t* b = &res_bufs[handle - 1];
    res_lock();
    res_conn_slot_t* c = res_conn_get(conn);
    if(!c) {
        res_unlock();
        return RES_MSG_INVALID;
    }
    if(c->endpoint < 0 || c->endpoint >= RES_EP_MAX ||
            !res_state->endpoints[c->endpoint].used) {
        res_unlock();
        return RES_MSG_CLOSED;
    }
    res_endpoint_slot_t* ep = &res_state->endpoints[c->endpoint];
    if((uint32_t)(ep->tail - ep->head) >= RES_QUEUE_MAX) {
        res_unlock();
        return RES_MSG_AGAIN;
    }
    int ri = -1;
    for(int i = 0; i < RES_REPLY_MAX; i++) {
        if(!res_state->replies[i].used) {
            ri = i;
            break;
        }
    }
    if(ri < 0) {
        res_unlock();
        return RES_MSG_LIMIT;
    }
    uint32_t gen = res_state->next_generation++;
    if(!gen)
        gen = res_state->next_generation++;
    res_reply_slot_t* r = &res_state->replies[ri];
    memset(r, 0, sizeof(*r));
    r->used = 1;
    r->endpoint = c->endpoint;
    r->generation = gen;
    r->shmid = b->shmid;
    r->size = b->size;
    r->capacity = b->capacity;
    r->rights = RES_BUFFER_RW;
    res_reply_t token = ((uint64_t)gen << 32) | (uint32_t)(ri + 1);
    res_queue_t* q = &ep->queue[ep->tail % RES_QUEUE_MAX];
    q->token = token;
    q->type = RES_MSG_BORROW_MUT;
    q->opcode = opcode;
    q->sender_pid = c->client_pid;
    q->sender_uuid = c->client_uuid;
    ep->tail++;
    res_unlock();

    for(;;) {
        res_lock();
        r = &res_state->replies[ri];
        if(!r->used || r->generation != gen) {
            res_unlock();
            return RES_MSG_CLOSED;
        }
        if(__atomic_load_n(&r->done, __ATOMIC_ACQUIRE)) {
            int err = r->error;
            uint64_t value = r->result;
            r->used = 0;
            res_unlock();
            if(err)
                return err;
            if(result)
                *result = value;
            return 0;
        }
        res_unlock();
        usleep(1000);
    }
}

static inline int res_try_receive(uint32_t endpoint, res_env_t* env) {
    if(!env || res_ipc_init() != 0)
        return RES_MSG_INVALID;
    res_lock();
    res_endpoint_slot_t* ep = res_ep_get(endpoint);
    if(!ep) {
        res_unlock();
        return RES_MSG_INVALID;
    }
    if(ep->head == ep->tail) {
        res_unlock();
        return RES_MSG_AGAIN;
    }
    res_queue_t q = ep->queue[ep->head % RES_QUEUE_MAX];
    ep->head++;
    uint32_t gen = 0;
    int ri = res_reply_index(q.token, &gen);
    if(ri < 0 || !res_state->replies[ri].used ||
            res_state->replies[ri].generation != gen) {
        res_unlock();
        memset(env, 0, sizeof(*env));
        env->msg.type = q.type;
        env->msg.opcode = q.opcode;
        return RES_MSG_CLOSED;
    }
    res_reply_slot_t* r = &res_state->replies[ri];
    int shmid = r->shmid;
    uint32_t size = r->size, capacity = r->capacity, rights = r->rights;
    r->server_pid = getpid();
    res_unlock();

    void* addr = NULL;
    if(shmid >= 0) {
        addr = shmat(shmid, NULL, 0);
        if(addr == NULL || addr == (void*)-1) {
            res_lock();
            if(res_state->replies[ri].used &&
                    res_state->replies[ri].generation == gen) {
                res_state->replies[ri].error = RES_MSG_INVALID;
                __atomic_store_n(&res_state->replies[ri].done, 1, __ATOMIC_RELEASE);
            }
            res_unlock();
            return RES_MSG_INVALID;
        }
    }
    memset(env, 0, sizeof(*env));
    env->msg.type = q.type;
    env->msg.opcode = q.opcode;
    env->msg.args[0] = (ewokos_addr_t)addr;
    env->msg.args[1] = size;
    env->msg.args[2] = capacity;
    env->msg.args[3] = rights;
    env->reply = q.token;
    env->sender_pid = q.sender_pid;
    env->sender_uuid = q.sender_uuid;
    res_lock();
    if(res_state->replies[ri].used && res_state->replies[ri].generation == gen)
        res_state->replies[ri].server_addr = (ewokos_addr_t)addr;
    res_unlock();
    return 0;
}

static inline int res_reply_memory(res_reply_t reply, uint64_t value) {
    if(res_ipc_init() != 0)
        return RES_MSG_NOMEM;
    uint32_t gen = 0;
    int ri = res_reply_index(reply, &gen);
    if(ri < 0)
        return RES_MSG_INVALID;
    ewokos_addr_t addr = 0;
    int detach = 0;
    res_lock();
    res_reply_slot_t* r = &res_state->replies[ri];
    if(!r->used || r->generation != gen) {
        res_unlock();
        return RES_MSG_INVALID;
    }
    addr = r->server_addr;
    if(addr && r->server_pid == getpid()) {
        detach = 1;
        r->server_addr = 0;
    }
    r->result = value;
    r->error = 0;
    __atomic_store_n(&r->done, 1, __ATOMIC_RELEASE);
    res_unlock();
    if(detach)
        shmdt((void*)addr);
    return 0;
}

/* A blocking loan is the only entry to the shell role. The compositor
 * authenticates every sender and wakes the worker only while a rendered
 * snapshot is needed. */
static inline int resident_client(int argc,char **argv,
        int (*render)(const resident_state_t *,resident_frame_t *)) {
    if(argc!=5) return 2;
    int parent=atoi(argv[3]);
    unsigned uuid=strtoul(argv[4],NULL,10);
    if(parent<=1 || !uuid || parent!=getppid() || !proc_check_uuid(parent,uuid))
        return 2;
    uint32_t conn;
    res_buffer_t mem;
    if(res_connect(argv[2],&conn) || res_buffer_alloc(sizeof(resident_page_t),&mem)) {
        klog("P15_CLIENT_LINK_FAILED\n");
        return 2;
    }
    resident_page_t *page=mem.addr;
    memset(page,0,sizeof(*page));
    int status=0;
    for(;;) {
        uint64_t result=0;
        if(res_lend_mut(conn,RS_MAGIC,mem.handle,0,&result) || !result) break;
        if(page->state.epoch==page->frame.epoch) continue;
        resident_frame_t *frame=&page->frame;
        frame->epoch=page->state.epoch;
        frame->modules=page->state.modules;
        frame->count=0;
        if(render(&page->state,frame) || frame->count>RS_COMMANDS) {
            klog("P15_CLIENT_RENDER_FAILED\n");
            status=1;
            break;
        }
    }
    res_buffer_free(mem.handle);
    res_disconnect(conn);
    return status;
}
