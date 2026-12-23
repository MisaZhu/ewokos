#include "xevtpool.h"
#include <stdlib.h>
#include <string.h>
#include <ewoksys/proc.h>
#include <ewoksys/vfs.h>
#include <pthread.h>

#define XEVT_MAX 128

typedef struct xevt_pool_item {
    xevent_t evt;	
    struct xevt_pool_item* next;
} xevt_item_t;

typedef struct evt_pool {
    xevt_item_t* head;
    xevt_item_t* tail;
    int pid;
    uint32_t node;
    uint32_t num;
    struct evt_pool *next;
    struct evt_pool *prev;
} xevt_pool_t;

static xevt_pool_t* _xevt_pool_head = NULL;
static pthread_mutex_t _evt_lock = PTHREAD_MUTEX_INITIALIZER;
static void evt_lock(void) { pthread_mutex_lock(&_evt_lock); }
static void evt_unlock(void) { pthread_mutex_unlock(&_evt_lock); }

/*overflow eviction must never eat a contact edge: a multi-finger drag
  floods the pool with MOVE frames, and blindly popping the oldest used
  to evict the RELEASE that followed - the client then kept the contact
  (its circle) forever, because after the last lift no further frame
  re-derives it. Only MOVE-only touch frames are superseded by newer
  positions and safe to drop; if none is queued the pool grows past the
  soft cap rather than lose a press/release edge.*/
static uint32_t _evicted;

static bool evt_droppable(const xevent_t* e) {
    if(e->type != XEVT_TOUCH_MT)
        return false;
    int n = e->state;
    if(n < 0)
        n = 0;
    if(n > X_TOUCH_MAX)
        n = X_TOUCH_MAX;
    if(n == 0)
        return false;
    for(int i = 0; i < n; i++) {
        if(e->value.touch.touchs[i].state != TOUCH_STATE_MOVE)
            return false;
    }
    return true;
}

/*unlink and free the oldest droppable item; false if none exists */
static bool pool_evict_move(xevt_pool_t* pool) {
    xevt_item_t* prev = NULL;
    xevt_item_t* item = pool->head;
    while(item != NULL) {
        if(evt_droppable(&item->evt)) {
            if(prev == NULL)
                pool->head = item->next;
            else
                prev->next = item->next;
            if(pool->tail == item)
                pool->tail = prev;
            free(item);
            pool->num--;
            _evicted++;
            return true;
        }
        prev = item;
        item = item->next;
    }
    return false;
}

static uint32_t create_evt_node(void) {
    fsinfo_t info;
    memset(&info, 0, sizeof(fsinfo_t));
    info.type = FS_TYPE_CHAR | FS_TYPE_ANNOUNIMOUS;
    info.stat.uid = getuid();
    info.stat.gid = getgid();
    info.stat.mode = 0600;
    if(vfs_new_node(&info, 0, true, false) != 0)
        return 0;
    return info.node;
}

static inline xevt_pool_t* get_pool(int pid) {
    xevt_pool_t* p = _xevt_pool_head;
    while(p != NULL) {
        if(proc_getpid(p->pid) == proc_getpid(pid))
            return p;
        p = p->next;
    }
    return NULL;
}

static xevt_pool_t* get_or_new_pool(int pid) {
    xevt_pool_t* pool = get_pool(pid);
    if(pool != NULL)
        return pool;

    pool = (xevt_pool_t*)calloc(1, sizeof(xevt_pool_t));
    if(pool == NULL)
        return NULL;
    pool->pid = proc_getpid(pid);
    pool->node = create_evt_node();
    if(pool->node == 0) {
        free(pool);
        return NULL;
    }
    if(_xevt_pool_head != NULL) {
        _xevt_pool_head->prev = pool;
        pool->next = _xevt_pool_head;
    }
    _xevt_pool_head = pool;
    return pool;
}

static void xevent_pool_push(xevt_pool_t* pool, xevent_t* evt) {
    xevt_item_t* item = (xevt_item_t*)calloc(1, sizeof(xevt_item_t));
    memcpy(&item->evt, evt, sizeof(xevent_t));

    if(pool->head == NULL)
        pool->head = item;

    if(pool->tail != NULL)
        pool->tail->next = item;
    pool->tail = item;
    pool->num++;
}

static inline bool xevent_pool_pop(xevt_pool_t* pool, xevent_t* evt) {
    if(pool->head == NULL || pool->num == 0)
        return false;

    if(evt != NULL)
        memcpy(evt, &pool->head->evt, sizeof(xevent_t));

    xevt_item_t* item = pool->head;
    pool->head = item->next;
    if(pool->head == NULL)
        pool->tail = NULL;
    free(item);
    pool->num--;
    return true;
}

void xevent_push(int pid, xevent_t* evt) {
    evt_lock();
    xevt_pool_t* pool = get_or_new_pool(pid);
    if(pool == NULL) {
        evt_unlock();
        return;
    }
    if(pool->num >= XEVT_MAX)
        (void)pool_evict_move(pool);
    xevent_pool_push(pool, evt);
    evt_unlock();
}

bool xevent_pop(int pid, xevent_t* evt) {
    evt_lock();
    xevt_pool_t* pool = get_pool(pid);
    bool ret = (pool == NULL) ? false : xevent_pool_pop(pool, evt);
    evt_unlock();
    return ret;
}

uint32_t xevent_get_node(int pid) {
    evt_lock();
    xevt_pool_t* pool = get_or_new_pool(pid);
    uint32_t node = (pool == NULL) ? 0 : pool->node;
    evt_unlock();
    return node;
}

void xevent_remove(int pid) {
    evt_lock();
    xevt_pool_t* pool = get_pool(pid);
    if(pool == NULL) {
        evt_unlock();
        return;
    }
    if(pool == _xevt_pool_head)
        _xevt_pool_head = pool->next;
    if(pool->next != NULL)
        pool->next->prev = pool->prev;
    if(pool->prev != NULL)
        pool->prev->next = pool->next;
    uint32_t node = pool->node;
    xevt_item_t* item = pool->head;
    evt_unlock();
    while(item != NULL) {
        xevt_item_t* it = item;
        item = item->next;
        free(it);
    }
    if(node != 0)
        vfs_del_node(node);
    free(pool);
}

void xevent_pool_init(void) {
    evt_lock();
    _xevt_pool_head = NULL;
    evt_unlock();
}

/*diagnostic snapshot for the 'stat' command: how many client pools and
  queued events the server still holds (a pool for a client that is long
  gone points at a leaked cleanup path)*/
void xevent_pool_stats(uint32_t* pools, uint32_t* events) {
    uint32_t p = 0;
    uint32_t e = 0;
    evt_lock();
    xevt_pool_t* pool = _xevt_pool_head;
    while(pool != NULL) {
        p++;
        e += pool->num;
        pool = pool->next;
    }
    evt_unlock();
    if(pools != NULL)
        *pools = p;
    if(events != NULL)
        *events = e;
}

uint32_t xevent_pool_evicted(void) {
    evt_lock();
    uint32_t e = _evicted;
    evt_unlock();
    return e;
}
