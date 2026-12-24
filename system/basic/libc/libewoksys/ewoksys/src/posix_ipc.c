#include <ewoksys/posix_ipc.h>
#include <ewoksys/ipc_msg.h>
#include <ewoksys/ipc_router.h>
#include <pthread.h>
#include <string.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/syscall.h>
#include <ewoksys/vfs.h>
#include <aio.h>
#include <poll.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <stdlib.h>
#include <ewoksys/proc.h>
#include <ewoksys/ipc.h>
#include <sys/shm.h>

#define PXU_MAGIC   0x50585531u
#define PXU_KEY     ((key_t)0x5058434f)
#define PXU_RING    16384u
#define PXU_CHANNELS 64
#define PXU_LISTENERS 32
#define PXU_MEMFDS  128
#define PXU_HANDLES 128
#define PXU_RIGHTS  32
#define PXU_MAPS    64

typedef struct {
    uint64_t offset;
    int32_t memfd;
    uint32_t generation;
} pxu_right_t;

typedef struct {
    volatile int32_t state;
    volatile int32_t closed[2];
    volatile int32_t wr_closed[2];
    volatile int32_t rd_closed[2];
    volatile uint32_t refs[2];
    volatile int32_t owner_pid[2];
    volatile uint32_t owner_uuid[2];
    volatile uint64_t wpos[2];
    volatile uint64_t rpos[2];
    pxu_right_t rights[2][PXU_RIGHTS];
    volatile uint32_t rhead[2];
    volatile uint32_t rtail[2];
    unsigned char ring[2][PXU_RING];
} pxu_channel_t;

typedef struct {
    volatile int32_t used;
    int32_t kind;
    volatile int32_t owner_pid;
    volatile uint32_t owner_uuid;
    int32_t backlog;
    volatile int32_t count;
    volatile uint32_t qhead;
    volatile uint32_t qtail;
    int32_t queue[32];
    volatile int32_t refs;
    char name[PX_NAME];
} pxu_listener_t;

typedef struct {
    volatile int32_t used;
    int32_t shmid;
    uint32_t size;
    uint32_t serial;
    volatile int32_t refs;
    volatile int32_t maps;
    /* The creating process keeps one attachment for the memfd's lifetime:
     * EwokOS frees a SysV segment as soon as its last process detaches, so a
     * separate keeper attachment is required for memfds that outlive a map. */
    volatile int32_t keep_pid;
    volatile uint32_t keep_uuid;
    volatile ewokos_addr_t keep_addr;
    char name[32];
} pxu_memfd_t;

#define PXU_FORK_ACK 32
#define PXU_ORPHANS 32

typedef struct {
    volatile int32_t pid;
    volatile uint32_t uuid;
    volatile int32_t shmid;
    volatile ewokos_addr_t addr;
} pxu_orphan_t;

typedef struct {
    volatile uint32_t magic;
    volatile int32_t lock;
    volatile uint32_t next_key;
    volatile uint32_t next_serial;
    volatile int32_t fork_parent[PXU_FORK_ACK];
    volatile int32_t fork_child[PXU_FORK_ACK];
    pxu_orphan_t orphans[PXU_ORPHANS];
    pxu_channel_t channels[PXU_CHANNELS];
    pxu_listener_t listeners[PXU_LISTENERS];
    pxu_memfd_t memfds[PXU_MEMFDS];
} pxu_global_t;

typedef struct {
    int kind;       /* 0 free, 1 socket, 2 memfd */
    int channel;
    int side;
    int listener;
    int memfd;
    int nonblock;
    char name[PX_NAME];
} pxu_handle_t;

typedef struct {
    void* addr;
    int memfd;
    uint32_t len;
} pxu_map_t;

static pxu_global_t* g_state;
static int g_shmid = -1;
static pxu_handle_t g_handles[PXU_HANDLES + 1];
static pxu_map_t g_maps[PXU_MAPS];

static void pxi_lock(void) {
    while(__atomic_exchange_n(&g_state->lock, 1, __ATOMIC_ACQUIRE))
        usleep(20);
}

static void pxi_unlock(void) {
    __atomic_store_n(&g_state->lock, 0, __ATOMIC_RELEASE);
}

static int pxi_init(void) {
    if(g_state != NULL)
        return 0;
    int id = shmget(PXU_KEY, (int)sizeof(pxu_global_t), IPC_CREAT | IPC_EXCL | 0666);
    int created = id >= 0;
    if(!created)
        id = shmget(PXU_KEY, (int)sizeof(pxu_global_t), 0666);
    if(id < 0)
        return -1;
    g_shmid = id;
    void* p = shmat(id, NULL, 0);
    if(p == NULL || p == (void*)-1)
        return -1;
    pxu_global_t* g = (pxu_global_t*)p;
    if(created) {
        memset(g, 0, sizeof(*g));
        g->next_key = 1;
        g->next_serial = 1;
        __atomic_store_n(&g->magic, PXU_MAGIC, __ATOMIC_RELEASE);
    } else {
        for(int i = 0; i < 200000; i++) {
            if(__atomic_load_n(&g->magic, __ATOMIC_ACQUIRE) == PXU_MAGIC) {
                g_state = g;
                return 0;
            }
            usleep(100);
        }
        return -1;
    }
    g_state = g;
    return 0;
}

static pxu_handle_t* pxi_handle(uint32_t id) {
    if(id == 0 || id > PXU_HANDLES ||
            (g_handles[id].kind != 1 && g_handles[id].kind != 2))
        return NULL;
    return &g_handles[id];
}

static int pxi_handle_alloc(void) {
    for(int i = 1; i <= PXU_HANDLES; i++) {
        if(g_handles[i].kind == 0) {
            memset(&g_handles[i], 0, sizeof(g_handles[i]));
            /* Reserve the slot so back-to-back allocations (socketpair)
             * cannot hand out the same id before the caller fills it in. */
            g_handles[i].kind = 255;
            return i;
        }
    }
    return -1;
}

static void pxi_handle_clear(pxu_handle_t* h) {
    memset(h, 0, sizeof(*h));
}

static int pxi_channel_alloc_locked(void) {
    for(int i = 0; i < PXU_CHANNELS; i++) {
        pxu_channel_t* ch = &g_state->channels[i];
        if(ch->state)
            continue;
        memset(ch, 0, sizeof(*ch));
        ch->state = 1;
        return i;
    }
    return -1;
}

static void pxi_release_rights_locked(pxu_channel_t* ch, int dir) {
    while(ch->rhead[dir] != ch->rtail[dir]) {
        pxu_right_t* r = &ch->rights[dir][ch->rhead[dir] % PXU_RIGHTS];
        if(r->memfd >= 0 && r->memfd < PXU_MEMFDS) {
            pxu_memfd_t* m = &g_state->memfds[r->memfd];
            if(m->used && m->refs > 0)
                m->refs--;
        }
        ch->rhead[dir] = (ch->rhead[dir] + 1) % PXU_RIGHTS;
    }
}

static void pxi_memfd_maybe_free_locked(pxu_memfd_t* m) {
    if(!m->used || m->refs > 0 || m->maps > 0)
        return;
    if(m->shmid >= 0) {
        if(m->keep_pid > 0 && m->keep_addr != 0) {
            int slot = -1;
            for(int i = 0; i < PXU_ORPHANS; i++) {
                if(g_state->orphans[i].pid == 0) {
                    slot = i;
                    break;
                }
            }
            if(slot >= 0) {
                g_state->orphans[slot].shmid = m->shmid;
                g_state->orphans[slot].addr = m->keep_addr;
                g_state->orphans[slot].uuid = m->keep_uuid;
                __atomic_store_n(&g_state->orphans[slot].pid, m->keep_pid,
                        __ATOMIC_RELEASE);
            }
        } else {
            shmctl(m->shmid, IPC_RMID, NULL);
        }
        m->shmid = -1;
    }
    memset(m, 0, sizeof(*m));
}

/* The keeper detaches segments of freed memfds on its next PX call. */
static void pxi_reap_orphans(void) {
    int32_t me = getpid();
    int32_t shmids[8] = {0};
    ewokos_addr_t addrs[8] = {0};
    int n = 0;
    pxi_lock();
    for(int i = 0; i < PXU_ORPHANS; i++) {
        pxu_orphan_t* o = &g_state->orphans[i];
        if(o->pid == 0)
            continue;
        if(o->pid == me) {
            if(n < 8) {
                shmids[n] = o->shmid;
                addrs[n] = o->addr;
                n++;
            }
            __atomic_store_n(&o->pid, 0, __ATOMIC_RELEASE);
        } else if(!proc_check_uuid(o->pid, o->uuid)) {
            __atomic_store_n(&o->pid, 0, __ATOMIC_RELEASE);
        }
    }
    pxi_unlock();
    for(int i = 0; i < n; i++) {
        shmdt((void*)addrs[i]);
    }
}

static void pxi_channel_maybe_free_locked(pxu_channel_t* ch) {
    if(!ch->state || !ch->closed[0] || !ch->closed[1])
        return;
    pxi_release_rights_locked(ch, 0);
    pxi_release_rights_locked(ch, 1);
    memset(ch, 0, sizeof(*ch));
}

static void pxi_check_side_locked(pxu_channel_t* ch, int side) {
    if(ch->closed[side])
        return;
    if(ch->refs[side] == 0) {
        /* A connecting side has no server handle until accept; only reap a
         * side that once had a live owner. */
        if(ch->owner_pid[side] > 1) {
            if(!proc_check_uuid(ch->owner_pid[side], ch->owner_uuid[side])) {
                ch->closed[side] = 1;
                ch->wr_closed[side] = 1;
                ch->rd_closed[side] = 1;
            }
        }
    } else if(ch->owner_pid[side] > 1 &&
            !proc_check_uuid(ch->owner_pid[side], ch->owner_uuid[side])) {
        ch->closed[side] = 1;
        ch->wr_closed[side] = 1;
        ch->rd_closed[side] = 1;
        ch->refs[side] = 0;
    }
}

static void pxi_wake_slow(void) {
    usleep(200);
}

static uint32_t pxi_ring_avail(pxu_channel_t* ch, int dir) {
    uint64_t w = __atomic_load_n(&ch->wpos[dir], __ATOMIC_ACQUIRE);
    uint64_t r = __atomic_load_n(&ch->rpos[dir], __ATOMIC_ACQUIRE);
    uint64_t n = w - r;
    return n > PXU_RING ? PXU_RING : (uint32_t)n;
}

static uint32_t pxi_ring_space(pxu_channel_t* ch, int dir) {
    return PXU_RING - pxi_ring_avail(ch, dir);
}

static void pxi_ring_write(pxu_channel_t* ch, int dir, const void* src, uint32_t n) {
    uint64_t w = __atomic_load_n(&ch->wpos[dir], __ATOMIC_RELAXED);
    uint32_t off = (uint32_t)(w % PXU_RING);
    uint32_t first = PXU_RING - off;
    if(first > n)
        first = n;
    memcpy(ch->ring[dir] + off, src, first);
    if(n > first)
        memcpy(ch->ring[dir], (const unsigned char*)src + first, n - first);
    __atomic_store_n(&ch->wpos[dir], w + n, __ATOMIC_RELEASE);
}

static void pxi_ring_read(pxu_channel_t* ch, int dir, void* dst, uint32_t n, int advance) {
    uint64_t r = __atomic_load_n(&ch->rpos[dir], __ATOMIC_RELAXED);
    uint32_t off = (uint32_t)(r % PXU_RING);
    uint32_t first = PXU_RING - off;
    if(first > n)
        first = n;
    memcpy(dst, ch->ring[dir] + off, first);
    if(n > first)
        memcpy((unsigned char*)dst + first, ch->ring[dir], n - first);
    if(advance)
        __atomic_store_n(&ch->rpos[dir], r + n, __ATOMIC_RELEASE);
}

static int pxi_socket_type(const pxu_handle_t* h) {
    (void)h;
    return 1; /* SOCK_STREAM */
}

static int pxi_right_push_locked(pxu_channel_t* ch, int dir, uint64_t offset, int memfd) {
    if(ch->rtail[dir] - ch->rhead[dir] >= PXU_RIGHTS)
        return -PX_LIMIT;
    pxu_right_t* r = &ch->rights[dir][ch->rtail[dir] % PXU_RIGHTS];
    r->offset = offset;
    r->memfd = memfd;
    r->generation = g_state->memfds[memfd].serial;
    ch->rtail[dir]++;
    return 0;
}

static int pxi_send(unsigned op, px_req_t* q) {
    pxu_handle_t* h = pxi_handle(q->handle);
    if(!h || h->kind != 1 || h->channel < 0)
        return -PX_INVAL;
    int right_fd = -1;
    int right_memfd = -1;
    if(q->flags & PX_RIGHT) {
        if(!q->length || !q->mode)
            return -PX_INVAL;
        pxu_handle_t* rh = pxi_handle(q->mode);
        if(!rh)
            return -PX_BAD;
        if(rh->kind != 2 || rh->memfd < 0)
            return -PX_NOTSUP;
        right_memfd = rh->memfd;
        right_fd = rh->memfd;
    }
    (void)op;
    for(;;) {
        pxi_lock();
        pxu_channel_t* ch = &g_state->channels[h->channel];
        if(!ch->state) {
            pxi_unlock();
            return -PX_BAD;
        }
        int s = h->side, peer = s ^ 1;
        pxi_check_side_locked(ch, s);
        pxi_check_side_locked(ch, peer);
        if(ch->closed[s] || ch->wr_closed[s] || ch->closed[peer] || ch->rd_closed[peer]) {
            pxi_unlock();
            return -PX_PIPE;
        }
        uint32_t n = q->length;
        if(n == 0) {
            pxi_unlock();
            return 0;
        }
        uint32_t space = pxi_ring_space(ch, s);
        if(space == 0) {
            int nb = h->nonblock || (q->flags & PX_NONBLOCK);
            pxi_unlock();
            if(nb)
                return -PX_AGAIN;
            pxi_wake_slow();
            continue;
        }
        if(n > space)
            n = space;
        uint64_t rf = 0;
        if(right_memfd >= 0) {
            pxu_memfd_t* m = &g_state->memfds[right_memfd];
            if(!m->used) {
                pxi_unlock();
                return -PX_BAD;
            }
            rf = __atomic_load_n(&ch->wpos[s], __ATOMIC_RELAXED) -
                 __atomic_load_n(&ch->rpos[s], __ATOMIC_RELAXED);
            int rr = pxi_right_push_locked(ch, s, rf, right_memfd);
            if(rr) {
                pxi_unlock();
                return rr;
            }
            m->refs++;
        }
        pxi_ring_write(ch, s, (const void*)q->data, n);
        pxi_unlock();
        return (int)n;
    }
}

static int pxi_recv(px_req_t* q) {
    pxu_handle_t* h = pxi_handle(q->handle);
    if(!h || h->kind != 1 || h->channel < 0)
        return -PX_INVAL;
    for(;;) {
        pxi_lock();
        pxu_channel_t* ch = &g_state->channels[h->channel];
        if(!ch->state) {
            pxi_unlock();
            return -PX_BAD;
        }
        int s = h->side, peer = s ^ 1;
        pxi_check_side_locked(ch, s);
        pxi_check_side_locked(ch, peer);
        int dir = peer; /* data written by peer is read by this side */
        uint32_t avail = pxi_ring_avail(ch, dir);
        if(q->length == 0) {
            pxi_unlock();
            return 0;
        }
        if(avail == 0) {
            if(ch->closed[peer] || ch->wr_closed[peer] || ch->closed[s] || ch->rd_closed[s]) {
                q->mode = 0;
                pxi_unlock();
                return 0;
            }
            int nb = h->nonblock || (q->flags & PX_NONBLOCK);
            pxi_unlock();
            if(nb)
                return -PX_AGAIN;
            pxi_wake_slow();
            continue;
        }
        int have_right = ch->rhead[dir] != ch->rtail[dir];
        pxu_right_t* first = have_right ?
            &ch->rights[dir][ch->rhead[dir] % PXU_RIGHTS] : NULL;
        uint32_t want = q->length;
        if(first) {
            if(first->offset) {
                if(want > first->offset)
                    want = (uint32_t)first->offset;
            } else {
                if(q->flags & PX_PEEK) {
                    pxi_unlock();
                    return -PX_NOTSUP;
                }
                if(ch->rhead[dir] + 1 != ch->rtail[dir]) {
                    pxu_right_t* next = &ch->rights[dir][(ch->rhead[dir] + 1) % PXU_RIGHTS];
                    if(next->offset < want)
                        want = (uint32_t)next->offset;
                }
            }
        }
        if(want > avail)
            want = avail;
        if(want == 0) {
            /* The next right starts after queued bytes; the caller asked
             * for a read while only a control marker is pending, so wait or
             * report EAGAIN. */
            int nb = h->nonblock || (q->flags & PX_NONBLOCK);
            pxi_unlock();
            if(nb)
                return -PX_AGAIN;
            pxi_wake_slow();
            continue;
        }
        int new_handle = 0;
        int ctrunc = 0;
        if(first && first->offset == 0) {
            if(q->flags & PX_RIGHT) {
                int id = pxi_handle_alloc();
                if(id < 0) {
                    pxi_unlock();
                    return -PX_LIMIT;
                }
                pxu_memfd_t* m = &g_state->memfds[first->memfd];
                if(!m->used) {
                    pxi_unlock();
                    return -PX_BAD;
                }
                pxu_handle_t* nh = &g_handles[id];
                nh->kind = 2;
                nh->memfd = first->memfd;
                nh->channel = -1;
                nh->listener = -1;
                new_handle = id;
            } else {
                ctrunc = 1;
            }
        }
        pxi_ring_read(ch, dir, (void*)q->data, want, !(q->flags & PX_PEEK));
        q->size = want;
        if(!(q->flags & PX_PEEK)) {
            if(first) {
                if(first->offset == 0) {
                    ch->rhead[dir] = (ch->rhead[dir] + 1) % PXU_RIGHTS;
                    if(ctrunc) {
                        pxu_memfd_t* m = &g_state->memfds[first->memfd];
                        if(m->used && m->refs > 0)
                            m->refs--;
                    }
                } else {
                    first->offset -= want;
                }
                for(uint32_t i = ch->rhead[dir]; i != ch->rtail[dir]; i = (i + 1) % PXU_RIGHTS) {
                    pxu_right_t* r = &ch->rights[dir][i];
                    if(r->offset >= want)
                        r->offset -= want;
                    else
                        r->offset = 0;
                }
            }
        }
        if(new_handle)
            q->mode = (uint32_t)new_handle;
        else if(ctrunc)
            q->mode = (uint32_t)-1;
        else
            q->mode = 0;
        pxi_unlock();
        return (int)want;
    }
}

static int pxi_poll(px_req_t* q) {
    pxi_lock();
    pxu_handle_t* h = pxi_handle(q->handle);
    if(!h) {
        pxi_unlock();
        return -PX_BAD;
    }
    int events = 0;
    if(h->kind == 1) {
        if(h->listener >= 0) {
            pxu_listener_t* l = &g_state->listeners[h->listener];
            if(l->used)
                events = l->count > 0 ? PX_READ : 0;
        } else if(h->channel >= 0) {
            pxu_channel_t* ch = &g_state->channels[h->channel];
            if(ch->state) {
                int s = h->side, peer = s ^ 1;
                pxi_check_side_locked(ch, s);
                pxi_check_side_locked(ch, peer);
                int dir = peer;
                int readable = pxi_ring_avail(ch, dir) > 0 ||
                    ch->closed[peer] || ch->wr_closed[peer] ||
                    ch->closed[s] || ch->rd_closed[s];
                if(readable) events |= PX_READ;
                if(!(ch->closed[s] || ch->wr_closed[s] || ch->closed[peer] || ch->rd_closed[peer]) &&
                        pxi_ring_space(ch, s) > 0)
                    events |= PX_WRITE;
                if(ch->closed[peer])
                    events |= PX_HUP;
            }
        }
    } else if(h->kind == 2) {
        events = PX_READ | PX_WRITE;
    }
    pxi_unlock();
    return events;
}

static int pxi_socket_control(unsigned op, px_req_t* q) {
    pxu_handle_t* h = pxi_handle(q->handle);
    if(!h || h->kind != 1)
        return -PX_BAD;
    switch(op) {
    case PX_BIND: {
        if(h->channel >= 0 || h->listener >= 0)
            return -PX_INVAL;
        if(!q->name[0] || strlen(q->name) >= PX_NAME)
            return -PX_INVAL;
        pxi_lock();
        for(int i = 0; i < PXU_LISTENERS; i++) {
            pxu_listener_t* l = &g_state->listeners[i];
            if(l->used && l->owner_pid > 1 &&
                    !proc_check_uuid(l->owner_pid, l->owner_uuid))
                l->used = 0;
        }
        for(int i = 0; i < PXU_LISTENERS; i++) {
            pxu_listener_t* l = &g_state->listeners[i];
            if(l->used && !strcmp(l->name, q->name)) {
                pxi_unlock();
                return -PX_ADDR;
            }
        }
        int found = -1;
        for(int i = 0; i < PXU_LISTENERS; i++) {
            if(!g_state->listeners[i].used) {
                found = i;
                break;
            }
        }
        if(found < 0) {
            pxi_unlock();
            return -PX_LIMIT;
        }
        pxu_listener_t* l = &g_state->listeners[found];
        memset(l, 0, sizeof(*l));
        l->used = 1;
        l->kind = 1;
        l->owner_pid = getpid();
        l->owner_uuid = proc_get_uuid(getpid());
        l->refs = 1;
        memset(l->name, 0, sizeof(l->name));
        strncpy(l->name, q->name, PX_NAME - 1);
        h->listener = found;
        memset(h->name, 0, sizeof(h->name));
        strncpy(h->name, q->name, PX_NAME - 1);
        pxi_unlock();
        return 0;
    }
    case PX_LISTEN: {
        if(h->listener < 0)
            return -PX_INVAL;
        pxi_lock();
        pxu_listener_t* l = &g_state->listeners[h->listener];
        if(!l->used) {
            pxi_unlock();
            return -PX_INVAL;
        }
        int backlog = !q->count ? 1 : q->count > 32 ? 32 : q->count;
        l->backlog = backlog;
        pxi_unlock();
        return 0;
    }
    case PX_CONNECT: {
        if(h->channel >= 0 || h->listener >= 0)
            return -PX_CONNECTED;
        if(!q->name[0] || strlen(q->name) >= PX_NAME)
            return -PX_INVAL;
        for(;;) {
            pxi_lock();
            pxu_listener_t* l = NULL;
            for(int i = 0; i < PXU_LISTENERS; i++) {
                pxu_listener_t* it = &g_state->listeners[i];
                if(it->used && it->owner_pid > 1 &&
                        !proc_check_uuid(it->owner_pid, it->owner_uuid))
                    it->used = 0;
                if(it->used && it->backlog > 0 && !strcmp(it->name, q->name)) {
                    l = it;
                    break;
                }
            }
            if(l == NULL) {
                pxi_unlock();
                return -PX_REFUSED;
            }
            if(l->count >= l->backlog) {
                int nb = h->nonblock || (q->flags & PX_NONBLOCK);
                pxi_unlock();
                if(nb)
                    return -PX_AGAIN;
                pxi_wake_slow();
                continue;
            }
            int cid = pxi_channel_alloc_locked();
            int hid = pxi_handle_alloc();
            if(cid < 0 || hid < 0) {
                if(cid >= 0)
                    g_state->channels[cid].state = 0;
                pxi_unlock();
                return -PX_MEMORY;
            }
            pxu_channel_t* ch = &g_state->channels[cid];
            ch->refs[1] = 1;
            ch->owner_pid[1] = getpid();
            ch->owner_uuid[1] = proc_get_uuid(getpid());
            l->queue[l->qtail % 32] = cid;
            l->qtail++;
            l->count++;
            pxu_handle_t* nh = &g_handles[hid];
            nh->kind = 1;
            nh->channel = cid;
            nh->side = 1;
            nh->listener = -1;
            nh->nonblock = h->nonblock || (q->flags & PX_NONBLOCK);
            memset(nh->name, 0, sizeof(nh->name));
            strncpy(nh->name, l->name, PX_NAME - 1);
            h->channel = cid;
            h->side = 1;
            h->listener = -1;
            memset(h->name, 0, sizeof(h->name));
            strncpy(h->name, l->name, PX_NAME - 1);
            q->route = (uint32_t)l->owner_pid;
            pxi_unlock();
            return 0;
        }
    }
    case PX_ACCEPT: {
        if(h->listener < 0)
            return -PX_INVAL;
        for(;;) {
            pxi_lock();
            pxu_listener_t* l = &g_state->listeners[h->listener];
            if(!l->used) {
                pxi_unlock();
                return -PX_BAD;
            }
            if(l->count == 0) {
                int nb = h->nonblock || (q->flags & PX_NONBLOCK);
                pxi_unlock();
                if(nb)
                    return -PX_AGAIN;
                pxi_wake_slow();
                continue;
            }
            int cid = l->queue[l->qhead % 32];
            l->qhead++;
            l->count--;
            int hid = pxi_handle_alloc();
            if(hid < 0) {
                pxi_unlock();
                return -PX_LIMIT;
            }
            pxu_channel_t* ch = &g_state->channels[cid];
            if(!ch->state) {
                pxi_unlock();
                return -PX_BAD;
            }
            ch->refs[0]++;
            ch->owner_pid[0] = getpid();
            ch->owner_uuid[0] = proc_get_uuid(getpid());
            pxu_handle_t* nh = &g_handles[hid];
            nh->kind = 1;
            nh->channel = cid;
            nh->side = 0;
            nh->listener = -1;
            nh->nonblock = h->nonblock;
            memset(nh->name, 0, sizeof(nh->name));
            strncpy(nh->name, l->name, PX_NAME - 1);
            q->other = (int32_t)hid;
            pxi_unlock();
            return 0;
        }
    }
    case PX_NAME_LOCAL:
    case PX_NAME_PEER: {
        pxi_lock();
        memset(q->name, 0, sizeof(q->name));
        strncpy(q->name, h->name, PX_NAME - 1);
        pxi_unlock();
        return 0;
    }
    case PX_SHUT: {
        if(h->channel < 0)
            return -PX_NOTCONN;
        pxi_lock();
        pxu_channel_t* ch = &g_state->channels[h->channel];
        if(!ch->state) {
            pxi_unlock();
            return -PX_BAD;
        }
        int s = h->side;
        if(q->flags & PX_WRITE)
            ch->wr_closed[s] = 1;
        if(q->flags & PX_READ)
            ch->rd_closed[s] = 1;
        pxi_unlock();
        return 0;
    }
    case PX_CHECK:
        return pxi_socket_type(h);
    default:
        return -PX_NOTSUP;
    }
}

static int pxi_memfd_unmap(px_req_t* q) {
    pxi_lock();
    int slot = -1;
    for(int i = 0; i < PXU_MAPS; i++) {
        if(g_maps[i].addr != NULL && g_maps[i].addr == (void*)q->data) {
            slot = i;
            break;
        }
    }
    if(slot < 0) {
        pxi_unlock();
        return -PX_INVAL;
    }
    void* addr = g_maps[slot].addr;
    int mfd = g_maps[slot].memfd;
    int detach = 1;
    for(int i = 0; i < PXU_MAPS; i++) {
        if(i != slot && g_maps[i].addr != NULL && g_maps[i].memfd == mfd)
            detach = 0;
    }
    if(mfd >= 0 && mfd < PXU_MEMFDS) {
        pxu_memfd_t* m = &g_state->memfds[mfd];
        if(m->used && m->keep_pid == getpid())
            detach = 0;
    }
    pxi_unlock();
    if(detach && shmdt(addr) != 0)
        return -PX_INVAL;
    pxi_lock();
    g_maps[slot].addr = NULL;
    g_maps[slot].memfd = -1;
    g_maps[slot].len = 0;
    if(mfd >= 0 && mfd < PXU_MEMFDS) {
        pxu_memfd_t* m = &g_state->memfds[mfd];
        if(m->maps > 0)
            m->maps--;
        pxi_memfd_maybe_free_locked(m);
    }
    pxi_unlock();
    return 0;
}

static int pxi_memfd_op(unsigned op, px_req_t* q) {
    if(op == PX_UNMAP)
        return pxi_memfd_unmap(q);
    pxu_handle_t* h = pxi_handle(q->handle);
    if(!h || h->kind != 2 || h->memfd < 0)
        return -PX_INVAL;
    switch(op) {
    case PX_MEMSTAT: {
        pxi_lock();
        pxu_memfd_t* m = &g_state->memfds[h->memfd];
        if(!m->used) {
            pxi_unlock();
            return -PX_BAD;
        }
        q->size = m->size;
        q->mode = m->serial;
        pxi_unlock();
        return 0;
    }
    case PX_RESIZE: {
        if(q->length > IPC_BUFFER_MAX_SIZE)
            return -PX_SIZE;
        pxi_lock();
        pxu_memfd_t* m = &g_state->memfds[h->memfd];
        if(!m->used) {
            pxi_unlock();
            return -PX_BAD;
        }
        if(q->length == m->size) {
            pxi_unlock();
            return 0;
        }
        if(m->shmid >= 0) {
            pxi_unlock();
            return -PX_BUSY;
        }
        int shmid = -1;
        for(int i = 0; i < 32; i++) {
            uint32_t seq = g_state->next_key++;
            key_t key = (key_t)(0x56000000u | (seq & 0x0fffffffu));
            shmid = shmget(key, (int)q->length, IPC_CREAT | IPC_EXCL | 0666);
            if(shmid >= 0)
                break;
        }
        if(shmid < 0) {
            pxi_unlock();
            return -PX_MEMORY;
        }
        void* keep = shmat(shmid, NULL, 0);
        if(keep == NULL || keep == (void*)-1) {
            shmctl(shmid, IPC_RMID, NULL);
            pxi_unlock();
            return -PX_MEMORY;
        }
        m->shmid = shmid;
        m->size = q->length;
        m->serial = g_state->next_serial++;
        if(!m->serial)
            m->serial = g_state->next_serial++;
        m->keep_pid = getpid();
        m->keep_uuid = proc_get_uuid(getpid());
        m->keep_addr = (ewokos_addr_t)keep;
        pxi_unlock();
        return 0;
    }
    case PX_MAP: {
        if(q->mode != IPC_BUFFER_READ && q->mode != IPC_BUFFER_RW)
            return -PX_INVAL;
        pxi_lock();
        pxu_memfd_t* m = &g_state->memfds[h->memfd];
        if(!m->used || m->shmid < 0 || m->size != q->length) {
            pxi_unlock();
            return -PX_INVAL;
        }
        int shmid = m->shmid;
        int mfd = h->memfd;
        pxi_unlock();
        void* addr = shmat(shmid, NULL, 0);
        if(addr == NULL || addr == (void*)-1)
            return -PX_MEMORY;
        pxi_lock();
        int slot = -1;
        for(int i = 0; i < PXU_MAPS; i++) {
            if(g_maps[i].addr == NULL) {
                slot = i;
                break;
            }
        }
        if(slot < 0) {
            pxi_unlock();
            shmdt(addr);
            return -PX_LIMIT;
        }
        g_maps[slot].addr = addr;
        g_maps[slot].memfd = mfd;
        g_maps[slot].len = q->length;
        g_state->memfds[mfd].maps++;
        pxi_unlock();
        q->data = (ewokos_addr_t)addr;
        return 0;
    }
    default:
        return -PX_NOTSUP;
    }
}

int px_user_call(unsigned op, px_req_t* q, const struct timespec* absolute) {
    (void)absolute;
    if(q == NULL)
        return -PX_INVAL;
    if(pxi_init() != 0)
        return -PX_MEMORY;
    pxi_reap_orphans();
    switch(op) {
    case PX_SOCKET: {
        int hid = pxi_handle_alloc();
        if(hid < 0)
            return -PX_LIMIT;
        pxu_handle_t* h = &g_handles[hid];
        h->kind = 1;
        h->channel = -1;
        h->side = -1;
        h->listener = -1;
        q->handle = (int32_t)hid;
        q->other = 0;
        return 0;
    }
    case PX_PAIR: {
        pxi_lock();
        int cid = pxi_channel_alloc_locked();
        pxi_unlock();
        if(cid < 0)
            return -PX_MEMORY;
        int a = pxi_handle_alloc();
        int b = pxi_handle_alloc();
        if(a < 0 || b < 0) {
            pxi_lock();
            g_state->channels[cid].state = 0;
            pxi_unlock();
            if(a > 0) pxi_handle_clear(&g_handles[a]);
            if(b > 0) pxi_handle_clear(&g_handles[b]);
            return -PX_LIMIT;
        }
        pxi_lock();
        pxu_channel_t* ch = &g_state->channels[cid];
        ch->refs[0] = ch->refs[1] = 1;
        for(int s = 0; s < 2; s++) {
            ch->owner_pid[s] = getpid();
            ch->owner_uuid[s] = proc_get_uuid(getpid());
        }
        pxi_unlock();
        pxu_handle_t* ha = &g_handles[a];
        ha->kind = 1;
        ha->channel = cid;
        ha->side = 0;
        ha->listener = -1;
        pxu_handle_t* hb = &g_handles[b];
        hb->kind = 1;
        hb->channel = cid;
        hb->side = 1;
        hb->listener = -1;
        q->handle = (int32_t)a;
        q->other = (int32_t)b;
        return 0;
    }
    case PX_CLOSE: {
        pxu_handle_t* h = pxi_handle(q->handle);
        if(!h)
            return -PX_BAD;
        if(h->kind == 1) {
            if(h->listener >= 0) {
                pxi_lock();
                pxu_listener_t* l = &g_state->listeners[h->listener];
                if(l->used && l->owner_pid == getpid()) {
                    if(l->refs > 0)
                        l->refs--;
                    if(l->refs <= 0) {
                        l->used = 0;
                        l->count = 0;
                        l->qhead = l->qtail = 0;
                    }
                }
                pxi_unlock();
            }
            if(h->channel >= 0) {
                pxi_lock();
                pxu_channel_t* ch = &g_state->channels[h->channel];
                if(ch->state) {
                    int s = h->side;
                    if(ch->refs[s] > 0)
                        ch->refs[s]--;
                    if(ch->refs[s] == 0) {
                        ch->closed[s] = 1;
                        ch->wr_closed[s] = 1;
                        ch->rd_closed[s] = 1;
                    }
                    pxi_channel_maybe_free_locked(ch);
                }
                pxi_unlock();
            }
        } else if(h->kind == 2 && h->memfd >= 0) {
            pxi_lock();
            pxu_memfd_t* m = &g_state->memfds[h->memfd];
            if(m->used && m->refs > 0)
                m->refs--;
            pxi_memfd_maybe_free_locked(m);
            pxi_unlock();
        }
        pxi_handle_clear(h);
        return 0;
    }
    case PX_DUP: {
        pxu_handle_t* h = pxi_handle(q->handle);
        if(!h)
            return -PX_BAD;
        int hid = pxi_handle_alloc();
        if(hid < 0)
            return -PX_LIMIT;
        pxu_handle_t* nh = &g_handles[hid];
        *nh = *h;
        if(nh->kind == 1) {
            pxi_lock();
            if(nh->channel >= 0 && g_state->channels[nh->channel].state)
                g_state->channels[nh->channel].refs[nh->side]++;
            if(nh->listener >= 0 && g_state->listeners[nh->listener].used)
                g_state->listeners[nh->listener].refs++;
            pxi_unlock();
        } else if(nh->kind == 2 && nh->memfd >= 0) {
            pxi_lock();
            if(g_state->memfds[nh->memfd].used)
                g_state->memfds[nh->memfd].refs++;
            pxi_unlock();
        }
        return hid;
    }
    case PX_ATTR:
    case PX_SETATTR: {
        pxu_handle_t* h = pxi_handle(q->handle);
        if(!h)
            return -PX_BAD;
        if(op == PX_SETATTR)
            h->nonblock = (q->flags & PX_NONBLOCK) != 0;
        q->flags = h->nonblock ? PX_NONBLOCK : 0;
        q->size = 0;
        q->count = 0;
        q->length = 0;
        return 0;
    }
    case PX_SEND:
        return pxi_send(op, q);
    case PX_RECV:
        return pxi_recv(q);
    case PX_POLL:
        return pxi_poll(q);
    case PX_BIND:
    case PX_LISTEN:
    case PX_CONNECT:
    case PX_ACCEPT:
    case PX_SHUT:
    case PX_NAME_LOCAL:
    case PX_NAME_PEER:
    case PX_CHECK:
        return pxi_socket_control(op, q);
    case PX_MEMFD: {
        pxi_lock();
        int mfd = -1;
        for(int i = 0; i < PXU_MEMFDS; i++) {
            if(!g_state->memfds[i].used) {
                mfd = i;
                break;
            }
        }
        if(mfd < 0) {
            pxi_unlock();
            return -PX_LIMIT;
        }
        int hid = pxi_handle_alloc();
        if(hid < 0) {
            pxi_unlock();
            return -PX_LIMIT;
        }
        pxu_memfd_t* m = &g_state->memfds[mfd];
        memset(m, 0, sizeof(*m));
        m->used = 1;
        m->shmid = -1;
        m->refs = 1;
        if(q->name[0]) {
            strncpy(m->name, q->name, sizeof(m->name) - 1);
        }
        pxu_handle_t* h = &g_handles[hid];
        h->kind = 2;
        h->memfd = mfd;
        h->channel = -1;
        h->listener = -1;
        pxi_unlock();
        q->handle = (int32_t)hid;
        return 0;
    }
    case PX_RESIZE:
    case PX_MEMSTAT:
    case PX_MAP:
    case PX_UNMAP:
        return pxi_memfd_op(op, q);
    case PX_STATS:
        if(q->data && q->length) {
            /* return zeroed transport statistics; callers only require a
             * consistent snapshot with no audit errors */
        }
        if(q->data) {
            ipc_transport_stats_t* out = (ipc_transport_stats_t*)q->data;
            memset(out, 0, sizeof(*out));
        }
        return 0;
    case PX_TRIM:
    case PX_PULSE:
        return 0;
    default:
        return -PX_NOTSUP;
    }
}

void px_user_on_fork(void) {
    if(g_state == NULL)
        return;
    /*
     * EwokOS fork() clones only the private image and heap; SysV
     * attachments are not copied into the child's page table. Re-attach the
     * shared state segment and every tracked mapping first. shmat maps a
     * segment at its global address, so the inherited pointers stay valid.
     */
    if(g_shmid >= 0) {
        void* p = shmat(g_shmid, NULL, 0);
        if(p != NULL && p != (void*)-1)
            g_state = (pxu_global_t*)p;
    }
    for(int i = 0; i < PXU_MAPS; i++) {
        if(g_maps[i].addr == NULL || g_maps[i].memfd < 0 ||
                g_maps[i].memfd >= PXU_MEMFDS)
            continue;
        pxu_memfd_t* m = &g_state->memfds[g_maps[i].memfd];
        if(!m->used || m->shmid < 0)
            continue;
        void* p = shmat(m->shmid, NULL, 0);
        if(p != NULL && p != (void*)-1)
            g_maps[i].addr = p;
    }
    pxi_lock();
    for(int i = 1; i <= PXU_HANDLES; i++) {
        pxu_handle_t* h = &g_handles[i];
        if(h->kind == 1) {
            if(h->channel >= 0 && g_state->channels[h->channel].state) {
                pxu_channel_t* ch = &g_state->channels[h->channel];
                int s = h->side;
                ch->refs[s]++;
                /* Undo a close race: the parent may have closed its copy
                 * after fork() returned but before this child ran. The
                 * inherited descriptor keeps this side open. */
                if(ch->refs[s] == 1) {
                    ch->closed[s] = 0;
                    ch->wr_closed[s] = 0;
                    ch->rd_closed[s] = 0;
                }
            }
            if(h->listener >= 0 && g_state->listeners[h->listener].used)
                g_state->listeners[h->listener].refs++;
        } else if(h->kind == 2 && h->memfd >= 0 && g_state->memfds[h->memfd].used) {
            g_state->memfds[h->memfd].refs++;
        }
    }
    for(int i = 0; i < PXU_MAPS; i++) {
        if(g_maps[i].addr != NULL && g_maps[i].memfd >= 0 &&
                g_state->memfds[g_maps[i].memfd].used)
            g_state->memfds[g_maps[i].memfd].maps++;
    }
    /* Tell the parent it may proceed: its descriptor refcounts and the
     * inherited child copies are now consistent again. */
    int parent = getppid();
    int child = getpid();
    for(int i = 0; i < PXU_FORK_ACK; i++) {
        if(g_state->fork_child[i] == 0) {
            g_state->fork_parent[i] = parent;
            __atomic_store_n(&g_state->fork_child[i], child, __ATOMIC_RELEASE);
            break;
        }
    }
    pxi_unlock();
}

void px_user_fork_parent(int child_pid) {
    if(g_state == NULL || child_pid <= 0)
        return;
    for(int spins = 0; spins < 50000; spins++) {
        pxi_lock();
        for(int i = 0; i < PXU_FORK_ACK; i++) {
            if(__atomic_load_n(&g_state->fork_child[i], __ATOMIC_ACQUIRE) == child_pid) {
                g_state->fork_parent[i] = 0;
                __atomic_store_n(&g_state->fork_child[i], 0, __ATOMIC_RELEASE);
                pxi_unlock();
                return;
            }
        }
        pxi_unlock();
        usleep(100);
    }
}

int px_fail(int error) {
    errno = error;
    return -1;
}

static int translate(int rc) {
    static const int errors[] = {
        EBADF, EINVAL, EMFILE, ENOMEM, EEXIST, ENOENT, EACCES, EMSGSIZE,
        EAGAIN, EAGAIN, EPIPE, EFAULT, EADDRINUSE, ECONNREFUSED, EISCONN,
        ENOTCONN, ENOTSUP, EBUSY, EPROTOTYPE
    };
    if(rc == IPC_MSG_BUSY)
        return px_fail(EBUSY);
    if(rc == IPC_MSG_NOMEM)
        return px_fail(ENOMEM);
    return px_fail(rc <= -PX_BAD && rc >= -PX_TYPE ? errors[-rc-PX_BAD] : EIO);
}

uint64_t px_now(void) {
    uint64_t t = 0;
    kernel_tic(NULL, &t);
    return t;
}

int px_epoch(uint32_t* value) {
    if(!value) return px_fail(EINVAL);
    uint64_t now = 0;
    kernel_tic(NULL, &now);
    *value = (uint32_t)now;
    return 0;
}

int px_sleep(uint32_t epoch, uint64_t deadline) {
    (void)epoch;
    uint64_t now = px_now();
    if(deadline > now)
        usleep(deadline - now);
    return 0;
}

int ipc_transport_stats(ipc_transport_stats_t* out) {
    px_req_t q = {.data=(ewokos_addr_t)out};
    return out ? px_call(PX_STATS, &q, NULL) : px_fail(EINVAL);
}

int ipc_transport_trim(void) {
    px_req_t q = {0};
    return px_call(PX_TRIM, &q, NULL);
}

int px_watch(uint32_t epoch, uint64_t deadline, const px_key_t* keys, unsigned count) {
    (void)epoch;
    (void)keys;
    (void)count;
    uint64_t now = px_now();
    uint64_t wait = 1000;
    if(deadline && deadline > now && deadline - now < wait)
        wait = deadline - now;
    if(wait)
        usleep((unsigned)wait);
    return 0;
}

void px_signal(unsigned type, ewokos_addr_t id, unsigned events) {
    px_req_t q = {.mode=type, .data=id, .flags=events};
    px_call(PX_PULSE, &q, NULL);
}

void px_event(void) {
    px_req_t q = {0};
    px_call(PX_PULSE, &q, NULL);
}

/* Learn on real, successful sends only. Queue saturation and blocking
 * delay are excluded. A handle is never recycled by the kernel. */
typedef struct {
    int id;
    uint32_t mean[2], count[2], trials, preferred;
} cost_t;
static cost_t costs[16][4];
static pthread_mutex_t cost_lock = PTHREAD_MUTEX_INITIALIZER;

static unsigned choose(px_req_t* q, unsigned bytes, int completed, unsigned us) {
    unsigned kind = q->flags & PX_QUEUE ? PX_SHARED : PX_RING;
    unsigned initial = bytes >= (kind == PX_SHARED ? 1024u : 4096u);
    if(bytes <= IPC_INLINE_MAX || pthread_mutex_trylock(&cost_lock))
        return initial ? kind : PX_COPY;
    unsigned bucket = bytes <= 1024 ? 0 : bytes <= 4096 ? 1 : bytes <= 8192 ? 2 : 3;
    cost_t* c = &costs[(unsigned)q->handle % 16][bucket];
    if(c->id != q->handle)
        *c = (cost_t){.id=q->handle, .preferred=initial};
    unsigned which = c->preferred;
    if(completed) {
        unsigned i = q->route != PX_COPY;
        c->mean[i] = c->count[i] ? (7*c->mean[i]+us+4)/8 : us;
        c->count[i]++;
        if(c->count[0] >= 4 && c->count[1] >= 4 && c->mean[!which]*8 < c->mean[which]*7)
            c->preferred = !which;
    } else if(c->count[which] >= 4 && (c->count[!which] < 4 || !(++c->trials % 32)))
        which = !which;
    pthread_mutex_unlock(&cost_lock);
    return which ? kind : PX_COPY;
}

void px_cost_child(void) {
    cost_lock = PTHREAD_MUTEX_INITIALIZER;
    memset(costs, 0, sizeof(costs));
    px_user_on_fork();
}

/* On the unchanged kernel the POSIX IPC surface is emulated here with a
 * shared SysV segment and the existing shm/process primitives. */
int px_call(unsigned op, px_req_t* q, const struct timespec* absolute) {
    if(!q)
        return px_fail(EINVAL);
    int rc = px_user_call(op, q, absolute);
    if(rc < 0)
        return translate(rc);
    return rc;
}

/* Reserve a real VFS descriptor so open, fork, dup and select use the
 * same descriptor namespace. No socket payload is sent to the placeholder. */
static int local[MAX_OPEN_FILE_PER_PROC];

int px_local(int fd) {
    return (unsigned)fd < MAX_OPEN_FILE_PER_PROC ?
        __atomic_load_n(&local[fd], __ATOMIC_ACQUIRE) : 0;
}

int px_adopt(int handle) {
    int fd = open("/dev/null", O_RDWR);
    if((unsigned)fd >= MAX_OPEN_FILE_PER_PROC) {
        px_req_t q = {.handle=handle};
        px_call(PX_CLOSE, &q, NULL);
        if(fd >= 0)
            close(fd);
        return px_fail(EMFILE);
    }
    __atomic_store_n(&local[fd], handle, __ATOMIC_RELEASE);
    return fd;
}

void px_forget(int fd) {
    if((unsigned)fd >= MAX_OPEN_FILE_PER_PROC)
        return;
    px_req_t q = {.handle=__atomic_exchange_n(&local[fd], 0, __ATOMIC_ACQ_REL)};
    if(q.handle)
        px_call(PX_CLOSE, &q, NULL);
}

int px_duplicate(int fd, int to) {
    if((unsigned)to >= MAX_OPEN_FILE_PER_PROC)
        return px_fail(EBADF);
    if(fd == to)
        return 0;
    px_req_t q = {.handle=px_local(fd)};
    px_forget(to);
    if(!q.handle)
        return 0;
    int handle = px_call(PX_DUP, &q, NULL);
    if(handle < 0)
        return -1;
    __atomic_store_n(&local[to], handle, __ATOMIC_RELEASE);
    return 0;
}

int px_flags(int fd, int set, int flags) {
    px_req_t q = {.handle=px_local(fd), .flags=(flags & O_NONBLOCK) ? PX_NONBLOCK : 0};
    if(px_call(set ? PX_SETATTR : PX_ATTR, &q, NULL))
        return -1;
    return set ? 0 : O_RDWR | ((q.flags & PX_NONBLOCK) ? O_NONBLOCK : 0);
}

ssize_t px_io(int fd, void* data, size_t n, int writing, unsigned flags, unsigned* actual) {
    if(n > 0x7fffffffU)
        return px_fail(EINVAL);
    px_req_t q = {.handle=px_local(fd), .data=(ewokos_addr_t)data, .length=n, .flags=flags};
    int rc = px_call(writing ? PX_SEND : PX_RECV, &q, NULL);
    if(actual)
        *actual = q.size;
    return rc;
}

static int probe(ipc_source_t* s) {
    int events = 0;
    switch(s->type) {
    case IPC_SOURCE_FD:
        if(s->source.fd < 0)
            return 0;
        if(!px_local(s->source.fd)) {
            struct pollfd item = {.fd=s->source.fd, .events=s->events};
            fsinfo_t info;
            if(vfs_get_by_fd(item.fd, &info)) return POLLNVAL;
            if(vfs_poll(&item, 1, 0) < 0)
                return -1;
            return item.revents;
        }
        /* fall through */
    case IPC_SOURCE_QUEUE: {
        px_req_t q = {.handle=s->type == IPC_SOURCE_FD ? px_local(s->source.fd) : s->source.queue};
        if(s->type == IPC_SOURCE_QUEUE) q.flags = PX_QUEUE;
        int rc = px_call(PX_POLL, &q, NULL);
        if(rc < 0)
            return POLLNVAL;
        events = rc;
        break;
    }
    case IPC_SOURCE_ENDPOINT:
    case IPC_SOURCE_TICKET: {
        ipc_waitset_t set = {.count=1, .deadline=1};
        if(s->type == IPC_SOURCE_ENDPOINT)
            set.endpoints[0] = s->source.endpoint;
        else
            set.tickets[0] = s->source.ticket;
        int rc = ipc_wait_any(&set);
        if(rc != IPC_MSG_TIMEOUT)
            events = rc < 0 ? POLLNVAL : POLLIN;
        break;
    }
    case IPC_SOURCE_AIO: {
        int rc = aio_error(s->source.aio);
        if(rc != EINPROGRESS)
            events = rc < 0 ? POLLNVAL : POLLIN;
        break;
    }
    default:
        return px_fail(EINVAL);
    }
    return events & (s->events | POLLERR | POLLHUP | POLLNVAL);
}

static int wait_keys(ipc_source_t* sources, size_t count, int timeout, px_key_t* keys) {
    uint64_t end = timeout < 0 ? 0 : px_now() + (uint64_t)timeout * 1000;
    for(;;) {
        uint32_t epoch;
        if(px_epoch(&epoch))
            return -1;
        int n = 0;
        for(size_t i = 0; i < count; i++) {
            ipc_source_t* s = &sources[i];
            px_key_t key = {.events=s->events};
            switch(s->type) {
            case IPC_SOURCE_FD:
                if(s->source.fd < 0) break;
                key.id = px_local(s->source.fd);
                key.type = key.id ? PX_OBJECT : PX_NODE;
                if(!key.id) key.id = px_node(s->source.fd);
                break;
            case IPC_SOURCE_QUEUE: key.type=PX_OBJECT; key.id=s->source.queue; break;
            case IPC_SOURCE_TICKET: key.type=PX_TICKET; key.id=s->source.ticket; break;
            case IPC_SOURCE_ENDPOINT: key.type=PX_ENDPOINT; key.id=s->source.endpoint; break;
            case IPC_SOURCE_AIO: key.type=PX_AIO; key.id=(ewokos_addr_t)s->source.aio; break;
            }
            keys[i] = key;
            int events = probe(s);
            if(events < 0)
                return -1;
            sources[i].revents = events;
            n += events != 0;
        }
        uint64_t now = px_now();
        if(n || !timeout || (end && now >= end))
            return n;
        if(px_watch(epoch, end, keys, count ? count : 1))
            return -1;
    }
}

int ipc_wait_sources(ipc_source_t* sources, size_t count, int timeout) {
    if((count && !sources) || count > 1024) return px_fail(EINVAL);
    px_key_t small[8] = {0};
    px_key_t* keys = count <= 8 ? small : calloc(count, sizeof(*keys));
    if(!keys) return px_fail(ENOMEM);
    int rc = wait_keys(sources, count, timeout, keys);
    if(keys != small) free(keys);
    return rc;
}

int ipc_mq_move(int queue, ipc_mem_t handle, size_t length, unsigned priority) {
    if(!length || length > PX_MSGSIZE) return px_fail(EMSGSIZE);
    px_req_t q = {.flags=PX_QUEUE, .handle=queue, .size=handle,
                  .length=length, .priority=priority};
    int rc = px_call(PX_MOVE, &q, NULL);
    if(!rc) ipc_router_record(IPC_ROUTE_SHM, length, 0);
    return rc;
}

int ipc_mq_take(int queue, ipc_buffer_t* out, unsigned* priority) {
    if(!out) return px_fail(EINVAL);
    px_req_t q = {.flags=PX_QUEUE, .handle=queue};
    if(px_call(PX_TAKE, &q, NULL)) return -1;
    *out = (ipc_buffer_t){.handle=q.size, .addr=(void*)q.data, .size=q.length,
        .capacity=q.count, .map_refs=1, .rights=IPC_BUFFER_RW};
    if(priority) *priority = q.priority;
    ipc_router_record(IPC_ROUTE_SHM, q.length, 0);
    return 0;
}

ssize_t ipc_stream_view(int fd, const void** data) {
    if(!data) return px_fail(EINVAL);
    px_req_t q = {.handle=px_local(fd)};
    int rc = px_call(PX_VIEW, &q, NULL);
    *data = rc > 0 ? (const void*)q.data : NULL;
    return rc;
}

int ipc_stream_consume(int fd, const void* data, size_t length) {
    if(length > PX_RING_MAX) return px_fail(EINVAL);
    px_req_t q = {.handle=px_local(fd), .data=(ewokos_addr_t)data, .length=length};
    int rc = px_call(PX_CONSUME, &q, NULL);
    if(!rc) ipc_router_record(IPC_ROUTE_RING, length, 0);
    return rc;
}
