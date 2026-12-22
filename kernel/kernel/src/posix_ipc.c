#include <mm/ipc_buffer.h>
#include <kernel/system.h>
#include <kernel/posix_ipc.h>
#include <mm/kmalloc.h>
#include <kstring.h>

/* Serialized by kernel_lock. Names and open descriptions own separate
 * references. Peer links are weak and severed before destroying a socket. */
#define OBJECT_LIMIT 256
#define HANDLE_LIMIT 192
#define STREAM_BYTES PX_STREAM_BYTES
#define CHARGE(n) (((n) + PAGE_SIZE-1) / PAGE_SIZE * PAGE_SIZE)
#define DATA_LIMIT (4 * 1024 * 1024)
enum { MQ, STREAM, DGRAM, MEMFD };
/* Separate budget from socket buffers. Sized once, so live views cannot
 * be invalidated by a peer shrinking the file. */
#define MEMFD_LIMIT (64u * 1024 * 1024)
static unsigned memfd_bytes;

typedef struct right {
    struct right* next;
    struct description* desc;
    unsigned offset; /* position of the associated byte in the unread FIFO */
} right_t;

typedef struct item {
    struct item* next;
    uint32_t len, offset, priority;
    struct ipc_mem_object* shared;
    char bytes[];
} item_t;

typedef struct object {
    struct object *next, *peer, *pending, *tail, *sibling;
    struct px_ref* notify;
    int type, uid, gid;
    unsigned mode, refs, capacity, maxsize, count, bytes, backlog;
    bool accepted, connected, rd_closed, wr_closed;
    char name[PX_NAME];
    item_t *head, *last;
    struct ipc_mem_object* ring;
    unsigned cursor, views, window, quiet, serial, charge;
    bool saturated;
    right_t* rights;
    struct ipc_mem_object* file;
} object_t;

typedef struct description {
    object_t* obj;
    unsigned flags, refs;
} description_t;

typedef struct px_ref {
    struct px_ref* next;
    description_t* desc;
    int id;
    proc_space_t* space;
    ewokos_addr_t view;
    uint32_t arm, view_rights;
    bool fired;
} ref_t;

static object_t* objects;
static unsigned total, allocated, next_id, next_arm, serial;
ipc_transport_stats_t px_stats;

uint32_t px_object_id(proc_space_t* space, int handle) {
    for(ref_t* r=space->px_refs; r; r=r->next)
        if(r->id == handle) return r->desc->obj->serial;
    return 0;
}

static void signal_object(object_t* o, unsigned mask) {
    if(o) mailbox_event(PX_OBJECT, o->serial, mask, NULL);
}

static void writable(object_t* o) {
    signal_object(o->type == MQ ? o : o->peer, PX_WRITE);
}

static unsigned used_by(int uid) {
    unsigned sum = 0;
    for(object_t* o=objects; o; o=o->next)
        if(o->uid == uid) sum += o->charge;
    return sum;
}

static bool fits(object_t* o, unsigned bytes) {
    return allocated + bytes <= DATA_LIMIT &&
        (allocated + bytes <= PX_UID_LIMIT || used_by(o->uid) + bytes <= PX_UID_LIMIT);
}

static void charge(object_t* o, int delta) {
    o->charge += delta;
    allocated += delta;
    if(allocated > px_stats.peak_bytes) px_stats.peak_bytes = allocated;
}

static int snapshot(proc_t* p, px_req_t* q) {
    if(!user_write_ok(p, q->data, sizeof(px_stats))) return -PX_FAULT;
    ipc_transport_stats_t st = px_stats;
    st.page_size = PAGE_SIZE;
    st.uid_bytes = used_by(p->info.uid);
    for(object_t* o=objects; o; o=o->next) {
        st.objects++;
        unsigned bytes = o->ring ? CHARGE(o->window) : 0;
        unsigned count = 0, payload = 0;
        for(item_t* m=o->head; m; m=m->next) {
            bytes += sizeof(*m) + (m->shared ? CHARGE(m->len) : m->len);
            payload += m->len-m->offset;
            count++;
        }
        st.messages += count;
        st.live_bytes += bytes;
        if(bytes != o->charge || (!o->backlog && count != o->count) ||
                (!o->ring && payload != o->bytes) || (o->ring && o->bytes > o->window))
            st.audit_errors++;
    }
    if(st.live_bytes != allocated || st.objects != total) st.audit_errors++;
    memcpy((void*)q->data, &st, sizeof(st));
    return 0;
}

static object_t* create(int type, proc_t* p) {
    if(total >= OBJECT_LIMIT || serial == 0xffffffffu)
        return NULL;
    object_t* o = kmalloc(sizeof(*o));
    if(!o)
        return NULL;
    memset(o, 0, sizeof(*o));
    o->serial = ++serial;
    o->window = STREAM_BYTES;
    o->uid = p->info.uid;
    o->gid = p->info.gid;
    o->mode = 0600;
    o->type = type;
    o->maxsize = PX_MSGSIZE;
    o->capacity = PX_MAXMSG;
    o->next = objects;
    objects = o;
    total++;
    return o;
}

static void discard(object_t* o) {
    item_t* m = o->head;
    o->head = m->next;
    if(!o->head) o->last = NULL;
    o->bytes -= m->len - m->offset;
    o->count--;
    charge(o, -(int)(sizeof(*m) + (m->shared ? CHARGE(m->len) : m->len)));
    if(m->shared) ipc_shared_free(m->shared);
    kfree(m);
}

static void drop_ring(object_t* o) {
    ipc_shared_free(o->ring);
    charge(o, -(int)CHARGE(o->window));
    o->window = STREAM_BYTES;
    o->saturated = false;
    o->quiet = 0;
    o->ring = NULL;
    o->cursor = 0;
}

static void put_description(description_t* d);

static void pop_right(object_t* o) {
    right_t* first = o->rights;
    o->rights = first->next;
    put_description(first->desc);
    kfree(first);
}

static void destroy(object_t* o) {
    while(o->rights) pop_right(o);
    if(o->file) {
        memfd_bytes -= CHARGE(o->window);
        ipc_shared_free(o->file);
    }
    signal_object(o, PX_HUP);
    signal_object(o->peer, PX_HUP);
    if(o->ring) drop_ring(o);
    if(o->peer)
        o->peer->peer = NULL;
    while(o->pending) {
        object_t* child = o->pending;
        o->pending = child->sibling;
        destroy(child);
    }
    while(o->head)
        discard(o);
    object_t** link = &objects;
    while(*link != o)
        link = &(*link)->next;
    *link = o->next;
    total--;
    kfree(o);
}

bool px_overlaps(const proc_space_t* space, ewokos_addr_t start, ewokos_addr_t end) {
    for(ref_t* r = space->px_refs; r; r = r->next)
        if(r->view && start < r->view + CHARGE(r->desc->obj->window) && end > r->view)
            return true;
    return false;
}

static void release(ref_t** link) {
    ref_t* r = *link;
    *link = r->next;
    description_t* d = r->desc;
    object_t* o = d->obj;
    if(o->notify == r)
        o->notify = NULL;
    if(r->view) {
        ipc_shared_unmap(o->file ? o->file : o->ring, r->space, r->view);
        o->views--;
    }
    signal_object(o, PX_HUP);
    px_stats.handles--;
    kfree(r);
    put_description(d);
}

static void put_description(description_t* d) {
    object_t* o = d->obj;
    if(--d->refs == 0) {
        kfree(d);
        if(--o->refs == 0 && (o->type != MQ || !o->name[0]))
            destroy(o);
    }
}

void px_cleanup(proc_space_t* space) {
    while(space->px_refs)
        release(&space->px_refs);
}

static int install(proc_space_t* space, description_t* d, int id) {
    if(!id && next_id == 0x7fffffff)
        return -PX_LIMIT;
    unsigned count = 0;
    for(ref_t* it = space->px_refs; it; it = it->next)
        count++;
    if(count >= HANDLE_LIMIT)
        return -PX_LIMIT;
    ref_t* r = kmalloc(sizeof(*r));
    if(!r)
        return -PX_MEMORY;
    *r = (ref_t){.space=space, .desc=d, .id=id ? id : (int)++next_id, .next=space->px_refs};
    space->px_refs = r;
    px_stats.handles++;
    d->refs++;
    return r->id;
}

int px_clone(proc_space_t* dst, proc_space_t* src) {
    for(ref_t* r = src->px_refs; r; r = r->next) {
        if(install(dst, r->desc, r->id) < 0) {
            px_cleanup(dst);
            return -1;
        }
        if(!r->id) {
            object_t* file = r->desc->obj;
            ref_t* child = dst->px_refs;
            if(ipc_shared_inherit(file->file, dst, r->view, r->view_rights)) {
                px_cleanup(dst);
                return -1;
            }
            child->id = 0;
            child->view = r->view;
            child->view_rights = r->view_rights;
            file->views++;
        }
    }
    return 0;
}

static int attach(proc_t* p, object_t* o, unsigned flags) {
    description_t* d = kmalloc(sizeof(*d));
    if(!d)
        return -PX_MEMORY;
    *d = (description_t){.obj=o, .flags=flags & (PX_READ|PX_WRITE|PX_NONBLOCK)};
    int id = install(p->space, d, 0);
    if(id < 0)
        kfree(d);
    else
        o->refs++;
    return id;
}

static object_t* lookup(const char* name, int type) {
    for(object_t* o = objects; o; o = o->next)
        if(!o->accepted && o->type == type && o->name[0] && !strcmp(o->name, name))
            return o;
    return NULL;
}

static int access_ok(proc_t* p, object_t* o, unsigned flags) {
    if(p->info.uid == 0)
        return 1;
    unsigned rights = o->mode >> (o->uid == p->info.uid ? 6 : o->gid == p->info.gid ? 3 : 0);
    return (!(flags & PX_READ) || (rights & 4)) && (!(flags & PX_WRITE) || (rights & 2));
}

static int named(proc_t* p, unsigned op, px_req_t* q) {
    if(q->name[0] != '/' || !q->name[1])
        return -PX_INVAL;
    for(unsigned i = 1; q->name[i]; i++)
        if(q->name[i] == '/')
            return -PX_INVAL;
    object_t* o = lookup(q->name, MQ);
    if(op == PX_UNLINK) {
        if(!o)
            return -PX_MISSING;
        if(p->info.uid && p->info.uid != o->uid)
            return -PX_DENIED;
        o->name[0] = 0;
        if(!o->refs)
            destroy(o);
        return 0;
    }
    if(o) {
        if((q->flags & (PX_CREATE|PX_EXCL)) == (PX_CREATE|PX_EXCL))
            return -PX_EXISTS;
        if(!access_ok(p, o, q->flags))
            return -PX_DENIED;
        return attach(p, o, q->flags);
    }
    if(!(q->flags & PX_CREATE))
        return -PX_MISSING;
    if(!q->size || q->size > PX_MSGSIZE || !q->count || q->count > PX_MAXMSG)
        return -PX_INVAL;
    o = create(MQ, p);
    if(!o)
        return -PX_MEMORY;
    strcpy(o->name, q->name);
    o->capacity = q->count;
    o->maxsize = q->size;
    o->mode = q->mode & 0777;
    int id = attach(p, o, q->flags);
    if(id < 0)
        destroy(o);
    return id;
}

static void pair(object_t* a, object_t* b) {
    a->connected = b->connected = true;
    a->peer = b;
    b->peer = a;
}

static int socket_open(proc_t* p, unsigned op, px_req_t* q) {
    int type = q->flags & PX_DGRAM ? DGRAM : STREAM;
    object_t* a = create(type, p);
    if(!a)
        return -PX_MEMORY;
    int id = attach(p, a, PX_READ|PX_WRITE);
    if(id < 0) {
        destroy(a);
        return id;
    }
    q->handle = id;
    if(op == PX_PAIR) {
        object_t* b = create(type, p);
        int other = b ? attach(p, b, PX_READ|PX_WRITE) : -PX_MEMORY;
        if(other < 0) {
            if(b)
                destroy(b);
            release(&p->space->px_refs);
            return other;
        }
        q->other = other;
        pair(a, b);
    }
    return 0;
}

static int empty(description_t* d, px_req_t* q) {
    return (d->flags | q->flags) & PX_NONBLOCK ? -PX_AGAIN : -PX_BLOCK;
}

static bool full(object_t* o) {
    return o->type == STREAM ? o->bytes >= o->window : o->count >= o->capacity;
}

/* Change capacity only at a drained boundary. Never relocate a live
 * mapping or alter the short-write contract of a partially filled ring. */
static void tune_ring(object_t* o, unsigned n) {
    if(!o->ring || o->bytes || o->views) return;
    unsigned target = o->window;
    if(o->saturated && target < PX_RING_MAX) {
        target *= 2;
        o->quiet = 0;
    } else if(n <= target/4) {
        if(++o->quiet >= 4 && target > STREAM_BYTES) target /= 2;
    } else o->quiet = 0;
    o->saturated = false;
    if(target == o->window) return;
    int delta = (int)CHARGE(target) - (int)CHARGE(o->window);
    if(delta > 0 && !fits(o, delta)) return;
    struct ipc_mem_object* next = ipc_shared_new(target);
    if(!next) return;
    if(target > o->window) px_stats.grows++;
    else px_stats.shrinks++;
    ipc_shared_free(o->ring);
    o->ring = next;
    o->window = target;
    o->cursor = o->quiet = 0;
    charge(o, delta);
}

static int send_data(proc_t* p, description_t* d, px_req_t* q, ewokos_addr_t move_arg) {
    object_t* src = d->obj;
    object_t* o = src->type == MQ ? src : src->peer;
    if(!(d->flags & PX_WRITE))
        return -PX_BAD;
    if(src->type != MQ && !src->connected)
        return -PX_NOTCONN;
    if(src->wr_closed || !o || o->rd_closed)
        return -PX_PIPE;
    unsigned n = q->length;
    if(o->type == STREAM) {
        if(!n)
            return 0;
        if(q->route == PX_RING) tune_ring(o, n);
        if(n > o->window - o->bytes) n = o->window - o->bytes;
    }
    else if(n > o->maxsize)
        return -PX_SIZE;
    if(q->priority >= PX_PRIO)
        return -PX_INVAL;
    if(full(o))
        return empty(d, q);
    if(!move_arg && n && !user_read_ok(p, q->data, n))
        return -PX_FAULT;
    /* A direction uses a single FIFO representation until drained.
     * Never reorder a small write behind a pending ring segment. */
    unsigned want = q->route;
    q->route = PX_COPY;
    if(o->type == STREAM && !o->head) {
        if(!o->bytes && !o->views && o->ring && n <= STREAM_BYTES && want != PX_RING)
            drop_ring(o);
        if(!o->ring && want == PX_RING && fits(o, CHARGE(STREAM_BYTES))) {
            o->ring = ipc_shared_new(STREAM_BYTES);
            if(o->ring) charge(o, CHARGE(STREAM_BYTES));
        }
        if(o->ring) {
            ipc_shared_io(o->ring, (o->cursor + o->bytes) % o->window,
                          (void*)q->data, n, true);
            o->bytes += n;
            if(o->bytes == o->window) o->saturated = true;
            q->route = PX_RING;
            signal_object(o, PX_READ);
            return n;
        }
    }
    if(!fits(o, sizeof(item_t) + (move_arg ? CHARGE(n) : n))) {
        px_stats.violations++;
        return -PX_MEMORY;
    }
    struct ipc_mem_object* shared = NULL;
    if(!move_arg && o->type == MQ && n && want == PX_SHARED &&
            fits(o, sizeof(item_t) + CHARGE(n)))
        shared = ipc_shared_new(n);
    item_t* m = kmalloc(sizeof(*m) + (shared || move_arg ? 0 : n));
    if(!m) {
        if(shared) ipc_shared_free(shared);
        return -PX_MEMORY;
    }
    if(move_arg) {
        shared = ipc_shared_detach(p->space, q->size, n, move_arg, sizeof(*q));
        if(!shared) {
            kfree(m);
            return -PX_INVAL;
        }
    }
    m->shared = shared;
    charge(o, sizeof(*m) + (shared ? CHARGE(n) : n));
    m->len = n;
    m->offset = 0;
    m->priority = o->type == MQ ? q->priority : 0;
    if(shared) {
        if(!move_arg) ipc_shared_io(shared, 0, (void*)q->data, n, true);
        q->route = PX_SHARED;
    } else if(n)
        memcpy(m->bytes, (void*)q->data, n);
    item_t** link = &o->head;
    if(o->last && o->last->priority >= m->priority)
        link = &o->last->next;
    while(*link && (*link)->priority >= m->priority)
        link = &(*link)->next;
    m->next = *link;
    *link = m;
    if(!m->next) o->last = m;
    if(!o->count && o->notify) {
        o->notify->fired = true;
        o->notify = NULL;
    }
    o->count++;
    o->bytes += n;
    signal_object(o, PX_READ);
    return o->type == MQ ? 0 : (int)n;
}

static int receive_data(proc_t* p, description_t* d, px_req_t* q) {
    object_t* o = d->obj;
    if(!(d->flags & PX_READ))
        return -PX_BAD;
    if(o->type == MQ && q->length < o->maxsize)
        return -PX_SIZE;
    if(o->type != MQ && !o->connected)
        return -PX_NOTCONN;
    if(o->rd_closed || (o->type == STREAM && !q->length))
        return 0;
    q->route = PX_COPY;
    if(o->ring && o->bytes) {
        unsigned bytes = q->length < o->bytes ? q->length : o->bytes;
        if(!user_write_ok(p, q->data, bytes)) return -PX_FAULT;
        ipc_shared_io(o->ring, o->cursor, (void*)q->data, bytes, false);
        q->route = PX_RING;
        q->size = bytes;
        if(!(q->flags & PX_PEEK)) {
            o->cursor = (o->cursor + bytes) % o->window;
            o->bytes -= bytes;
            writable(o);
        }
        return bytes;
    }
    if(!o->head) {
        if(o->type != MQ && (!o->peer || o->peer->wr_closed))
            return 0;
        return empty(d, q);
    }
    unsigned n = o->type == STREAM ? o->bytes : o->head->len;
    if(n > q->length)
        n = q->length;
    if(n && !user_write_ok(p, q->data, n))
        return -PX_FAULT;
    q->priority = o->head->priority;
    q->size = o->type == STREAM ? n : o->head->len;
    unsigned done = 0;
    item_t* m = o->head;
    do {
        unsigned chunk = m->len - m->offset;
        if(chunk > n-done)
            chunk = n-done;
        if(m->shared) {
            ipc_shared_io(m->shared, 0, (void*)q->data, chunk, false);
            q->route = PX_SHARED;
        } else if(chunk)
            memcpy((void*)(q->data + done), m->bytes + m->offset, chunk);
        done += chunk;
        if(o->type != MQ && (q->flags & PX_PEEK))
            m = m->next;
        else if(o->type == STREAM && chunk < m->len - m->offset) {
            m->offset += chunk;
            o->bytes -= chunk;
        }
        else {
            discard(o);
            m = o->head;
        }
    } while(done < n);
    if(!(q->flags & PX_PEEK) || o->type == MQ)
        writable(o);
    return done;
}

static int readiness(object_t* o) {
    if(o->backlog)
        return o->pending ? PX_READ : 0;
    if(o->type == MQ)
        return (o->head ? PX_READ : 0) | (!full(o) ? PX_WRITE : 0);
    if(!o->connected)
        return 0;
    int events = o->head || o->bytes || o->rd_closed || !o->peer || o->peer->wr_closed ? PX_READ : 0;
    if(!o->peer)
        events |= PX_HUP;
    else if(!o->wr_closed && !o->peer->rd_closed && !full(o->peer))
        events |= PX_WRITE;
    return events;
}

static int socket_control(proc_t* p, unsigned op, description_t* d, px_req_t* q) {
    object_t* o = d->obj;
    if(o->type == MQ)
        return -PX_TYPE;
    switch(op) {
    case PX_BIND:
        if(!q->name[0] || o->name[0] || o->connected)
            return -PX_INVAL;
        if(lookup(q->name, o->type))
            return -PX_ADDR;
        strcpy(o->name, q->name);
        o->mode = q->mode & 0777;
        return 0;
    case PX_LISTEN:
        if(o->type != STREAM || o->connected || !o->name[0])
            return -PX_INVAL;
        o->backlog = !q->count ? 1 : q->count > 32 ? 32 : q->count;
        return 0;
    case PX_CONNECT: {
        if(o->connected || o->backlog)
            return -PX_CONNECTED;
        object_t* listener = lookup(q->name, o->type);
        if(!listener || !listener->backlog)
            return -PX_REFUSED;
        if(!access_ok(p, listener, PX_WRITE))
            return -PX_DENIED;
        if(listener->count >= listener->backlog) {
            q->route = listener->serial;
            return empty(d, q);
        }
        object_t* child = create(STREAM, p);
        if(!child)
            return -PX_MEMORY;
        child->accepted = true;
        strcpy(child->name, listener->name);
        pair(o, child);
        if(listener->tail)
            listener->tail->sibling = child;
        else
            listener->pending = child;
        listener->tail = child;
        listener->count++;
        signal_object(listener, PX_READ);
        break;
    }
    case PX_ACCEPT: {
        if(!o->backlog)
            return -PX_INVAL;
        if(!o->pending)
            return empty(d, q);
        object_t* child = o->pending;
        int id = attach(p, child, PX_READ|PX_WRITE);
        if(id < 0)
            return id;
        o->pending = child->sibling;
        child->sibling = NULL;
        if(!o->pending)
            o->tail = NULL;
        o->count--;
        q->other = id;
        break;
    }
    case PX_SHUT:
        if(!o->connected)
            return -PX_NOTCONN;
        if(q->flags & PX_READ) {
            o->rd_closed = true;
            while(o->rights) pop_right(o);
        }
        if(q->flags & PX_WRITE)
            o->wr_closed = true;
        break;
    case PX_NAME_LOCAL:
    case PX_NAME_PEER:
        if(op == PX_NAME_PEER && !o->peer)
            return -PX_NOTCONN;
        strcpy(q->name, op == PX_NAME_PEER ? o->peer->name : o->name);
        return 0;
    default:
        return -PX_INVAL;
    }
    signal_object(o, PX_READ|PX_WRITE);
    if(op == PX_SHUT) signal_object(o->peer, PX_READ|PX_WRITE);
    return 0;
}

/* Explicit extensions. A failed map leaves the queue head untouched. */
static int take_message(proc_t* p, description_t* d, px_req_t* q) {
    object_t* o = d->obj;
    if(o->type != MQ || !(d->flags & PX_READ)) return -PX_BAD;
    item_t* m = o->head;
    if(!m) return empty(d, q);
    if(!m->len) return -PX_SIZE;
    struct ipc_mem_object* pages = m->shared;
    if(!pages) {
        pages = ipc_shared_new(m->len);
        if(!pages) return -PX_MEMORY;
        ipc_shared_io(pages, 0, m->bytes, m->len, true);
    }
    ipc_buffer_t info;
    if(ipc_shared_adopt(pages, p->space, &info)) {
        if(!m->shared) ipc_shared_free(pages);
        return -PX_MEMORY;
    }
    q->data = (ewokos_addr_t)info.addr;
    q->length = info.size;
    q->size = info.handle;
    q->count = info.capacity;
    q->priority = m->priority;
    if(m->shared) {
        charge(o, -(int)(CHARGE(m->len) - m->len));
        m->shared = NULL;
    }
    discard(o);
    writable(o);
    return 0;
}

static int stream_view(ref_t* r, unsigned op, px_req_t* q) {
    object_t* o = r->desc->obj;
    if(o->type != STREAM || !o->connected) return -PX_TYPE;
    if(o->rd_closed) return op == PX_VIEW ? 0 : -PX_INVAL;
    if(o->head || o->rights) return -PX_NOTSUP;
    if(op == PX_CONSUME) {
        if(!r->view || q->data != r->view + o->cursor || q->length > o->bytes ||
                q->length > o->window-o->cursor) return -PX_INVAL;
        o->bytes -= q->length;
        o->cursor = (o->cursor + q->length) % o->window;
        writable(o);
        return 0;
    }
    if(!o->bytes)
        return !o->peer || o->peer->wr_closed ? 0 : empty(r->desc, q);
    if(!r->view) {
        r->view = ipc_shared_map(o->ring, r->space, IPC_BUFFER_READ);
        if(!r->view) return -PX_MEMORY;
        o->views++;
    }
    q->data = r->view + o->cursor;
    unsigned n = o->window - o->cursor;
    return n < o->bytes ? n : o->bytes;
}

/* Only fixed-size memfds may enter the queue. In particular, socket
 * references cannot form cycles. A short successful send queues once. */
static int send_right(proc_t* p, description_t* d, px_req_t* q) {
    if(d->obj->type != STREAM) return -PX_NOTSUP;
    if(!q->length || !q->mode) return -PX_INVAL;
    object_t* dst = d->obj->peer;
    if(!dst) return -PX_PIPE;
    ref_t* r = p->space->px_refs;
    while(r && r->id != (int)q->mode) r = r->next;
    if(!r) return -PX_BAD;
    if(!r->desc->obj->file) return -PX_NOTSUP;
    right_t** tail = &dst->rights;
    unsigned count = 0;
    while(*tail) {
        if(++count >= 32) return -PX_LIMIT;
        tail = &(*tail)->next;
    }
    right_t* entry = kmalloc(sizeof(*entry));
    if(!entry) return -PX_MEMORY;
    *entry = (right_t){.offset=dst->bytes, .desc=r->desc};
    int rc = send_data(p, d, q, 0);
    if(rc > 0) {
        entry->desc->refs++;
        *tail = entry;
    } else kfree(entry);
    return rc;
}

static int receive_stream(proc_t* p, description_t* d, px_req_t* q) {
    object_t* o = d->obj;
    right_t* first = o->rights;
    q->mode = 0;
    if(!first || !q->length) return receive_data(p, d, q);
    /* Never cross the next control boundary, even on ordinary read(). */
    if(first->offset) {
        if(q->length > first->offset) q->length = first->offset;
    } else {
        if(q->flags & PX_PEEK) return -PX_NOTSUP;
        if(first->next && q->length > first->next->offset)
            q->length = first->next->offset;
        if(q->flags & PX_RIGHT) {
            int handle = install(p->space, first->desc, 0);
            if(handle < 0) return handle;
            q->mode = handle;
        } else q->mode = (unsigned)-1; /* MSG_CTRUNC */
    }
    int rc = receive_data(p, d, q);
    if(rc <= 0) {
        if(q->flags & PX_RIGHT && q->mode) release(&p->space->px_refs);
        return rc;
    }
    if(!(q->flags & PX_PEEK)) {
        if(!first->offset) pop_right(o);
        for(right_t* it=o->rights; it; it=it->next) it->offset -= rc;
    }
    return rc;
}

static int memfd_op(proc_t* p, description_t* d, unsigned op, px_req_t* q) {
    object_t* o = d->obj;
    if(op == PX_MEMSTAT) {
        q->size = o->window;
        q->mode = o->serial;
        return 0;
    }
    if(op == PX_RESIZE) {
        if(q->length > IPC_BUFFER_MAX_SIZE) return -PX_SIZE;
        if(q->length == o->window) return 0;
        if(o->file) return -PX_BUSY;
        if(CHARGE(q->length) > MEMFD_LIMIT - memfd_bytes) return -PX_LIMIT;
        o->file = ipc_shared_new(q->length);
        if(!o->file) return -PX_MEMORY;
        o->window = q->length;
        memfd_bytes += CHARGE(o->window);
        return 0;
    }
    if(op != PX_MAP) return -PX_NOTSUP;
    if(!o->file || q->length != o->window ||
            (q->mode != IPC_BUFFER_READ && q->mode != IPC_BUFFER_RW))
        return -PX_INVAL;
    int id = install(p->space, d, 0);
    if(id < 0) return id;
    ref_t* mapping = p->space->px_refs;
    mapping->id = 0; /* hidden, survives close, released by munmap/exit */
    mapping->view_rights = q->mode;
    mapping->view = ipc_shared_map(o->file, p->space, q->mode);
    if(!mapping->view) {
        release(&p->space->px_refs);
        return -PX_MEMORY;
    }
    o->views++;
    q->data = mapping->view;
    return 0;
}

static int perform(proc_t* p, unsigned op, px_req_t* q, ewokos_addr_t arg) {
    if(op == PX_STATS) return snapshot(p, q);
    if(op == PX_TRIM) {
        ipc_shared_trim();
        return 0;
    }
    if(op == PX_PULSE) {
        if(q->mode == PX_AIO) mailbox_event(PX_AIO, q->data, PX_READ, p->space);
        else if(q->mode == PX_NODE || q->mode == PX_PRESENT || q->mode == PX_VIDEO)
            mailbox_event(q->mode, q->data, q->flags, NULL);
        else mailbox_event(0, 0, 0, NULL);
        return 0;
    }
    if(op == PX_OPEN || op == PX_UNLINK)
        return named(p, op, q);
    if(op == PX_SOCKET || op == PX_PAIR)
        return socket_open(p, op, q);
    if(op == PX_MEMFD) {
        object_t* file = create(MEMFD, p);
        if(!file) return -PX_MEMORY;
        file->window = 0;
        int id = attach(p, file, PX_READ | PX_WRITE);
        if(id < 0) destroy(file);
        return id;
    }
    ref_t** link = &p->space->px_refs;
    if(op == PX_UNMAP) {
        while(*link && ((*link)->id || (*link)->view != q->data))
            link = &(*link)->next;
        if(!*link || (*link)->desc->obj->window != q->length) return -PX_INVAL;
        release(link);
        return 0;
    }
    if(q->handle <= 0) return -PX_BAD;
    while(*link && (*link)->id != q->handle)
        link = &(*link)->next;
    ref_t* r = *link;
    if(!r)
        return -PX_BAD;
    description_t* d = r->desc;
    object_t* o = d->obj;
    if((o->type == MQ) != !!(q->flags & PX_QUEUE))
        return -PX_BAD;
    if(o->type == MEMFD && op != PX_CLOSE && op != PX_DUP &&
            op != PX_ATTR && op != PX_SETATTR && op != PX_POLL)
        return memfd_op(p, d, op, q);
    switch(op) {
    case PX_CLOSE:
        release(link);
        return 0;
    case PX_DUP:
        return install(p->space, d, 0);
    case PX_POLL:
        return readiness(o);
    case PX_SEND:
        if(q->flags & PX_RIGHT) return send_right(p, d, q);
        return send_data(p, d, q, 0);
    case PX_MOVE:
        if(o->type != MQ || !arg) return -PX_TYPE;
        return send_data(p, d, q, arg);
    case PX_TAKE:
        return take_message(p, d, q);
    case PX_VIEW:
    case PX_CONSUME:
        return stream_view(r, op, q);
    case PX_RECV:
        if(o->type == STREAM) return receive_stream(p, d, q);
        return receive_data(p, d, q);
    case PX_CHECK:
        return o->type;
    case PX_ATTR:
    case PX_SETATTR: {
        unsigned before = d->flags;
        if(op == PX_SETATTR)
            d->flags = (before & ~PX_NONBLOCK) | (q->flags & PX_NONBLOCK);
        q->flags = before;
        q->size = o->maxsize;
        q->count = o->capacity;
        q->length = o->count;
        return 0;
    }
    case PX_ARM:
        if(o->type != MQ || o->notify || r->arm)
            return -PX_BUSY;
        if(!++next_arm)
            next_arm++;
        r->arm = q->priority = next_arm;
        o->notify = r;
        break;
    case PX_DISARM:
        if(o->notify == r)
            o->notify = NULL;
        r->arm = 0;
        r->fired = false;
        break;
    case PX_NOTIFIED:
        if(!r->arm || r->arm != q->priority)
            return -PX_BAD;
        if(!r->fired)
            return -PX_BLOCK;
        r->arm = 0;
        r->fired = false;
        return 0;
    default:
        return socket_control(p, op, d, q);
    }
    signal_object(o, PX_READ);
    return 0;
}

int px_dispatch(proc_t* p, unsigned op, ewokos_addr_t arg) {
    px_req_t q;
    if(!user_read_ok(p, arg, sizeof(q)) || !user_write_ok(p, arg, sizeof(q)))
        return -PX_FAULT;
    memcpy(&q, (void*)arg, sizeof(q));
    if(q.name[PX_NAME-1])
        return -PX_INVAL;
    int rc = perform(p, op, &q, arg);
    /* Releasing a mapping can invalidate the request itself. Neither
     * PX_UNMAP nor PX_CLOSE has any output fields. */
    if((rc >= 0 && op != PX_UNMAP && op != PX_CLOSE) || (op == PX_CONNECT && rc == -PX_BLOCK))
        memcpy((void*)arg, &q, sizeof(q));
    return rc;
}
