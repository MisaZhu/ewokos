#include <kernel/kevqueue.h>
#include <kernel/kernel.h>
#include <kernel/core.h>
#include <queue.h>
#include <mm/kmalloc.h>
#include <kernel/proc.h>
#include <kstring.h>
#include <kprintf.h>
#include <stddef.h>

/*
 * Two queues feed the core proc.
 *
 * Lifecycle events sit in slots embedded in the task's proc_t (see
 * <kernel/kevqueue.h>), so at most two are queued per task. A task buried
 * before the core proc took its events leaves its proc_t behind as an
 * "orphan" that kev_pop() frees, and its pid stays reserved until then: the
 * core proc and vfsd key everything on the pid, so an old event must never
 * be delivered once the pid names another task. One orphan per pid also
 * bounds what a core proc that stopped draining can cost.
 *
 * Core dumps are diagnostics: they are large, come from the heap (with a
 * few static nodes behind it) and are dropped when too many pile up.
 */
typedef struct {
    queue_item_t item;
    kevent_t     ev;
    bool         reserve;
    bool         used;
} kev_dump_t;

#define KEV_DUMP_RESERVE_NUM 4
#define KEV_DUMP_MAX         32
static kev_dump_t _kev_dump_reserve[KEV_DUMP_RESERVE_NUM];

static queue_t  _kev_queue;
static queue_t  _kev_dump_queue;
static int32_t  _kev_lock = 0;
static uint8_t* _kev_pid_reserved = NULL;
static uint32_t _kev_dropped = 0;

static inline void kev_lock(void) {
#ifdef KERNEL_SMP
    mcore_lock(&_kev_lock);
#endif
}

static inline void kev_unlock(void) {
#ifdef KERNEL_SMP
    mcore_unlock(&_kev_lock);
#endif
}

int32_t kev_init(void) {
    queue_init(&_kev_queue);
    queue_init(&_kev_dump_queue);
    memset(_kev_dump_reserve, 0, sizeof(_kev_dump_reserve));
    _kev_lock = 0;
    _kev_dropped = 0;

    _kev_pid_reserved = (uint8_t*)kmalloc(_kernel_config.max_task_num);
    if(_kev_pid_reserved == NULL)
        return -1;
    memset(_kev_pid_reserved, 0, _kernel_config.max_task_num);
    return 0;
}

static void kev_wake_core(void) {
    if(_core_proc_pid >= 0) {
        proc_t* core = proc_get(_core_proc_pid);
        if(core != NULL)
            proc_wakeup(core);
    }
}

static void kev_slot_push(proc_t* proc, kev_slot_t* slot,
        uint32_t type, uint32_t arg0, uint32_t arg1) {
    kev_lock();
    slot->owner = proc;
    slot->type = type;
    slot->data[0] = arg0;
    slot->data[1] = arg1;
    slot->data[2] = 0;
    queue_link(&_kev_queue, &slot->item, slot);
    kev_unlock();
    kev_wake_core();
}

void kev_proc_created(proc_t* child, int32_t father_pid) {
    if(child == NULL)
        return;
    kev_slot_push(child, &child->kev.created, KEV_PROC_CREATED,
            (uint32_t)father_pid, (uint32_t)child->info.pid);
}

void kev_proc_exit(proc_t* proc) {
    if(proc == NULL)
        return;
    kev_slot_push(proc, &proc->kev.exit, KEV_PROC_EXIT,
            (uint32_t)proc->info.pid, 0);
}

static inline bool kev_proc_pending(const proc_t* proc) {
    return queue_linked(&proc->kev.created.item) ||
        queue_linked(&proc->kev.exit.item);
}

/*
 * The task is being buried and its proc_t is about to be freed. While the
 * core proc has not taken the task's events the block must stay: return
 * true and kev_pop() frees it, and releases the pid, with the last of them.
 */
bool kev_proc_keep(proc_t* proc) {
    bool keep = false;
    if(proc == NULL)
        return false;

    kev_lock();
    if(kev_proc_pending(proc)) {
        proc->kev.orphan = true;
        _kev_pid_reserved[proc->info.pid] = 1;
        keep = true;
    }
    kev_unlock();
    return keep;
}

bool kev_pid_reserved(int32_t pid) {
    if(pid < 0 || pid >= _kernel_config.max_task_num)
        return false;
    /* a byte, written under the kernel lock every task creation holds */
    return _kev_pid_reserved[pid] != 0;
}

static void kev_drop(uint32_t type, uint32_t arg0) {
    /* say so, but do not flood the console from a path that keeps failing */
    if((_kev_dropped++ & 0xff) == 0)
        printf("kev: event dropped (type %d, arg %d, dropped %d)\n",
                type, arg0, _kev_dropped);
}

static kev_dump_t* kev_dump_new(void) {
    kev_lock();
    bool full = queue_num(&_kev_dump_queue) >= KEV_DUMP_MAX;
    kev_unlock();
    if(full)
        return NULL;

    kev_dump_t* node = (kev_dump_t*)kmalloc(sizeof(kev_dump_t));
    if(node != NULL) {
        memset(node, 0, sizeof(kev_dump_t));
        return node;
    }

    kev_lock();
    for(uint32_t i = 0; i < KEV_DUMP_RESERVE_NUM; i++) {
        if(!_kev_dump_reserve[i].used) {
            node = &_kev_dump_reserve[i];
            memset(node, 0, sizeof(kev_dump_t));
            node->reserve = true;
            node->used = true;
            break;
        }
    }
    kev_unlock();
    return node;
}

static void kev_dump_free(kev_dump_t* node) {
    if(node->reserve) {
        kev_lock();
        node->used = false;
        kev_unlock();
    }
    else {
        kfree(node);
    }
}

/*
 * Enqueue a proc exception (core dump) snapshot for the core proc. The crash
 * info is copied into the queued event, so the core proc sees a fully-formed
 * record when it pops it even though the task is gone by then.
 */
void kev_push_core_dump(const kev_core_dump_t* dump) {
    kev_dump_t* node = kev_dump_new();
    if(node == NULL) {
        kev_drop(KEV_PROC_CORE_DUMP, (uint32_t)dump->pid);
        return;
    }
    node->ev.type = KEV_PROC_CORE_DUMP;
    node->ev.data[0] = (uint32_t)dump->pid;
    node->ev.data[1] = dump->reason;
    node->ev.data[2] = 0;
    node->ev.core_dump = *dump;

    kev_lock();
    queue_link(&_kev_dump_queue, &node->item, node);
    kev_unlock();
    kev_wake_core();
}

/*
 * The orphan's events are drained; release it through an RCU grace period
 * like every other proc_t free. The pid reservation rides along: it is
 * cleared only when the memory actually goes back, so a pid can never name
 * a new task while an old reader may still hold the buried proc_t.
 */
static void kev_proc_rcu_free(rcu_head_t* head) {
    proc_t* proc = (proc_t*)((char*)head - offsetof(proc_t, rcu));
    int32_t pid = proc->info.pid;
    if(pid >= 0 && pid < _kernel_config.max_task_num)
        _kev_pid_reserved[pid] = 0;
    kfree(proc);
}

/* ret is a user buffer the caller (sys_get_kevent) has checked as writable */
int32_t kev_pop(kevent_t* ret) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || ret == NULL ||
            cproc->info.pid != _core_proc_pid)	 //only core proc access allowed.
        return -1;

    /* a crash report goes out before the exit of the task it is about */
    kev_lock();
    kev_dump_t* dump = (kev_dump_t*)queue_pop(&_kev_dump_queue);
    kev_unlock();
    if(dump != NULL) {
        memcpy(ret, &dump->ev, sizeof(kevent_t));
        kev_dump_free(dump);
        return 0;
    }

    uint32_t type = 0;
    uint32_t data[3] = {0, 0, 0};
    proc_t* buried = NULL;

    kev_lock();
    kev_slot_t* slot = (kev_slot_t*)queue_pop(&_kev_queue);
    if(slot != NULL) {
        proc_t* owner = slot->owner;
        type = slot->type;
        data[0] = slot->data[0];
        data[1] = slot->data[1];
        data[2] = slot->data[2];
        if(owner != NULL && owner->kev.orphan && !kev_proc_pending(owner)) {
            buried = owner;
        }
    }
    kev_unlock();
    if(slot == NULL)
        return -1;
    if(buried != NULL)
        call_rcu(&buried->rcu, kev_proc_rcu_free);

    /* the whole event is user visible: nothing of the kernel may ride along */
    memset(ret, 0, sizeof(kevent_t));
    ret->type = type;
    ret->data[0] = data[0];
    ret->data[1] = data[1];
    ret->data[2] = data[2];
    return 0;
}
