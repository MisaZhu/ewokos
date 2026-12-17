#include <kernel/posix_ipc.h>
#include <mm/kmalloc.h>
#include <kstring.h>

/* Serialized by kernel_lock. Names and open descriptions own separate
 * references. Peer links are weak and severed before destroying a socket. */
#define OBJECT_LIMIT 256
#define HANDLE_LIMIT 192
#define STREAM_BYTES 16384
#define DATA_LIMIT (4 * 1024 * 1024)
enum { MQ, STREAM, DGRAM };

typedef struct item {
    struct item* next;
    uint32_t len, offset, priority;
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
} object_t;

typedef struct {
    object_t* obj;
    unsigned flags, refs;
} description_t;

typedef struct px_ref {
    struct px_ref* next;
    description_t* desc;
    int id;
    uint32_t arm;
    bool fired;
} ref_t;

static object_t* objects;
static unsigned total, allocated, next_id, next_arm;

static object_t* create(int type, proc_t* p) {
    if(total >= OBJECT_LIMIT)
        return NULL;
    object_t* o = kmalloc(sizeof(*o));
    if(!o)
        return NULL;
    memset(o, 0, sizeof(*o));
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
    allocated -= sizeof(*m) + m->len;
    kfree(m);
}

static void destroy(object_t* o) {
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

static void release(ref_t** link) {
    ref_t* r = *link;
    *link = r->next;
    description_t* d = r->desc;
    object_t* o = d->obj;
    if(o->notify == r)
        o->notify = NULL;
    kfree(r);
    if(--d->refs == 0) {
        kfree(d);
        if(--o->refs == 0 && (o->type != MQ || !o->name[0]))
            destroy(o);
    }
    mailbox_changed();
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
    *r = (ref_t){.desc=d, .id=id ? id : (int)++next_id, .next=space->px_refs};
    space->px_refs = r;
    d->refs++;
    return r->id;
}

int px_clone(proc_space_t* dst, proc_space_t* src) {
    for(ref_t* r = src->px_refs; r; r = r->next) {
        if(install(dst, r->desc, r->id) < 0) {
            px_cleanup(dst);
            return -1;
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
    return o->type == STREAM ? o->bytes >= STREAM_BYTES : o->count >= o->capacity;
}

static int send_data(proc_t* p, description_t* d, px_req_t* q) {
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
        if(n > STREAM_BYTES - o->bytes)
            n = STREAM_BYTES - o->bytes;
    }
    else if(n > o->maxsize)
        return -PX_SIZE;
    if(q->priority >= PX_PRIO)
        return -PX_INVAL;
    if(full(o))
        return empty(d, q);
    if(n && !user_read_ok(p, q->data, n))
        return -PX_FAULT;
    if(allocated + sizeof(item_t) + n > DATA_LIMIT)
        return -PX_MEMORY;
    item_t* m = kmalloc(sizeof(*m) + n);
    if(!m)
        return -PX_MEMORY;
    allocated += sizeof(*m) + n;
    m->len = n;
    m->offset = 0;
    m->priority = o->type == MQ ? q->priority : 0;
    if(n)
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
    mailbox_changed();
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
        if(chunk)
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
        mailbox_changed();
    return done;
}

static int readiness(object_t* o) {
    if(o->backlog)
        return o->pending ? PX_READ : 0;
    if(o->type == MQ)
        return (o->head ? PX_READ : 0) | (!full(o) ? PX_WRITE : 0);
    if(!o->connected)
        return 0;
    int events = o->head || o->rd_closed || !o->peer || o->peer->wr_closed ? PX_READ : 0;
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
        if(listener->count >= listener->backlog)
            return empty(d, q);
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
        if(q->flags & PX_READ)
            o->rd_closed = true;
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
    mailbox_changed();
    return 0;
}

static int perform(proc_t* p, unsigned op, px_req_t* q) {
    if(op == PX_PULSE) {
        mailbox_changed();
        return 0;
    }
    if(op == PX_OPEN || op == PX_UNLINK)
        return named(p, op, q);
    if(op == PX_SOCKET || op == PX_PAIR)
        return socket_open(p, op, q);
    ref_t** link = &p->space->px_refs;
    while(*link && (*link)->id != q->handle)
        link = &(*link)->next;
    ref_t* r = *link;
    if(!r)
        return -PX_BAD;
    description_t* d = r->desc;
    object_t* o = d->obj;
    if((o->type == MQ) != !!(q->flags & PX_QUEUE))
        return -PX_BAD;
    switch(op) {
    case PX_CLOSE:
        release(link);
        return 0;
    case PX_DUP:
        return install(p->space, d, 0);
    case PX_POLL:
        return readiness(o);
    case PX_SEND:
        return send_data(p, d, q);
    case PX_RECV:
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
    mailbox_changed();
    return 0;
}

int px_dispatch(proc_t* p, unsigned op, ewokos_addr_t arg) {
    px_req_t q;
    if(!user_read_ok(p, arg, sizeof(q)) || !user_write_ok(p, arg, sizeof(q)))
        return -PX_FAULT;
    memcpy(&q, (void*)arg, sizeof(q));
    if(q.name[PX_NAME-1])
        return -PX_INVAL;
    int rc = perform(p, op, &q);
    if(rc >= 0)
        memcpy((void*)arg, &q, sizeof(q));
    return rc;
}
