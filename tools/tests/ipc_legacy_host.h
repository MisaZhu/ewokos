/* Fixture for test_ipc_legacy.py. Only fields touched by extracted code. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

enum { IPC_IDLE, IPC_BUSY, BLOCK, WAIT, SLEEPING, READY };
typedef struct st_proc proc_t;
typedef struct item {
    struct item *prev, *next;
    proc_t *owner;
    int pid, queued;
    unsigned uuid;
} ipc_queue_item_t;
typedef struct {
    int client_pid;
    unsigned uid, state, client_uuid, call_id;
    uint64_t client_process_id;
} ipc_task_t;
typedef struct {
    ipc_task_t tasks[IPC_CTX_MAX];
    unsigned task_num, flags, pool_num;
    bool multi_task;
    struct { int pid; unsigned uuid, idle_sec; } pool[1];
    ipc_queue_item_t *wait_head, *wait_tail;
} ipc_server_t;
typedef struct { ipc_server_t ipc_server; uint64_t process_id; } space_t;
struct st_proc {
    struct { int pid; unsigned uuid, state; } info;
    proc_t *ipc_waiting_on;
    space_t *space;
    int block_by, wake_by, wake_pending;
    uint64_t sid;
};
typedef void context_t;
static struct { unsigned uptime_sec; } _kernel_info = {123};
static proc_t clients[6];
static int locked, locks, order;
static void proc_ipc_server_lock(ipc_server_t *s) { assert(!locked); locked = 1; locks++; }
static void proc_ipc_server_unlock(ipc_server_t *s) { assert(locked == 1); locked = 0; }
static void proc_lock_enter(void) { assert(locked == 1); locked++; }
static void proc_lock_leave(void) { assert(locked == 2); locked--; }
static void proc_unready_locked(proc_t *w, int state) { assert(locked == 2); w->info.state = state; }
static proc_t *proc_get(int pid) { return &clients[pid]; }
static void proc_wakeup(proc_t *p) {
    assert(!locked);
    order = order * 10 + p->info.pid;
    p->info.state = READY;
}
static bool deny(ipc_server_t *, ipc_task_t *);
#ifdef PROCESS_LIMIT
static bool ipc_server_client_busy_locked(ipc_server_t *, int32_t, uint32_t, uint64_t, const ipc_task_t *);
#else
static bool ipc_server_client_busy_locked(ipc_server_t *, int32_t, uint32_t, const ipc_task_t *);
#endif
static inline void ipc_waitq_link_tail(ipc_server_t *, ipc_queue_item_t *);
proc_t *proc_ipc_wakeup(proc_t *);
void proc_ipc_pool_park(context_t *, proc_t *, proc_t *, proc_t *);

#ifdef PROCESS_LIMIT
static void init_owner(proc_t *);
static proc_t thread(proc_t *, int);
static void capture(ipc_task_t *, proc_t *);

static void test_thread_admission(void) {
    space_t a = {0}, b = {0};
    proc_t parent = {.space = &a, .sid = 1};
    proc_t other = {.space = &b, .sid = 0x100000001ULL};
    init_owner(&parent);
    init_owner(&other);
    proc_t first = thread(&parent, 11), second = thread(&parent, 12);
    proc_t third = thread(&parent, 13), reused = thread(&other, 11);
    assert(first.space == second.space && second.space == third.space);
    assert(first.info.pid != second.info.pid && second.info.pid != third.info.pid);
    assert(first.info.pid == reused.info.pid && first.info.uuid != reused.info.uuid);

    ipc_server_t s = {.flags = IPC_MULTI_TASK, .multi_task = true};
    assert(IPC_CLIENT_PROC_INFLIGHT_MAX == 2);
    proc_t *threads[] = {&first, &second, &third};
    for (unsigned i = 0; i < 3; ++i) {
        ipc_task_t *slot = &s.tasks[i];
        slot->uid = ++s.task_num;
        slot->state = IPC_BUSY;
        capture(slot, threads[i]);
        assert(slot->client_process_id == parent.sid);
        assert(deny(&s, slot) == (i == 2));
    }
    /* Same PID, new UUID and address space. The low 32 SID bits also match. */
    capture(&s.tasks[2], &reused);
    assert(s.tasks[2].client_process_id == other.sid && !deny(&s, &s.tasks[2]));
    s.tasks[2] = (ipc_task_t){0};
    --s.task_num;
    assert(ipc_server_client_busy_locked(&s, third.info.pid, third.info.uuid, parent.sid, NULL));
    s.tasks[0] = (ipc_task_t){0};
    --s.task_num;
    assert(!ipc_server_client_busy_locked(&s, third.info.pid, third.info.uuid, parent.sid, NULL));
    puts("PASS thread identity capture, process limit, PID reuse and waiter retry");
}
#endif

int main(void) {
#ifdef PROCESS_LIMIT
    test_thread_admission();
#endif
    /* Four sparse slots, each empty, foreign, same PID or same identity. */
    for (unsigned pattern = 0; pattern < 256; ++pattern) {
        ipc_server_t s = {0};
        unsigned same_pid = 0;
        bool busy = false;
        for (unsigned j = 0; j < 4; ++j) {
            unsigned kind = (pattern >> (2*j)) & 3;
            if (!kind) continue;
            s.tasks[5*j] = (ipc_task_t){kind == 1 ? 8 : 7, j+1, IPC_BUSY,
                                         kind == 3 ? 42 : j, IPC_NON_RETURN};
            s.tasks[5*j].client_process_id = kind == 1 ? 8 : 7;
#ifdef PROCESS_LIMIT
            if (kind == 2) s.tasks[5*j].client_pid = 10 + j;
#endif
            ++s.task_num;
            same_pid += kind >= 2;
            busy |= kind == 3;
        }
#ifdef PROCESS_LIMIT
        assert(ipc_server_client_busy_locked(&s, 7, 42, 7, NULL) == (busy || same_pid >= 2));
#else
        assert(ipc_server_client_busy_locked(&s, 7, 42, NULL) == busy);
#endif
        s.tasks[4] = (ipc_task_t){7, 100, IPC_BUSY, 42, 0, 7};
        ++s.task_num;
        assert(deny(&s, &s.tasks[4]) == (busy || same_pid >= 2));
        s.flags = IPC_MULTI_CORE;
        assert(!deny(&s, &s.tasks[4]));
    }

    space_t space = {0};
    proc_t server = {.space = &space}, worker = {.info = {9, 99, READY}};
    ipc_server_t *s = &space.ipc_server;
    s->pool_num = 1;
    s->pool[0].pid = 9;
    s->pool[0].uuid = 99;
    clients[5] = (proc_t){.info = {5, 5, BLOCK}};
    proc_ipc_pool_park(NULL, &worker, &server, &clients[5]);
    assert(!locked && order == 5 && worker.info.state == BLOCK && s->pool[0].idle_sec == 123);
    int empty_park = locks;
    locks = 0;
    assert(!proc_ipc_wakeup(&server) && !locked);
    int empty_wake = locks;

    ipc_queue_item_t items[5] = {0};
    for (int i = 0; i < 5; ++i) {
        clients[i] = (proc_t){.info = {i, 1, i == 1 ? READY : i == 2 ? WAIT :
                                       i == 3 ? SLEEPING : BLOCK}, .ipc_waiting_on = &server};
        items[i] = (ipc_queue_item_t){.pid = i, .uuid = i ? 1 : 2, .owner = &clients[i]};
        ipc_waitq_link_tail(s, &items[i]);
    }
    s->task_num = IPC_CTX_MAX;
    assert(!proc_ipc_wakeup(&server) && s->wait_head == items);
    s->task_num--;
    order = 0;
    assert(proc_ipc_wakeup(&server) == &clients[2] && order == 2);
    assert(s->wait_head == &items[3] && !items[3].prev);
    s->task_num = 0;
    worker.info.state = READY;
    clients[5].info.state = BLOCK;
    proc_ipc_pool_park(NULL, &worker, &server, &clients[5]);
    assert(order == 2345 && !locked && !s->wait_head && !s->wait_tail);
    for (int i = 0; i < 5; ++i)
        assert(!items[i].queued && !clients[i].ipc_waiting_on);
#ifdef PROCESS_LIMIT
    space_t capped = {.process_id = 1}, eligible = {.process_id = 0x100000001ULL};
    s->multi_task = true;
    s->task_num = 2;
    for (int i = 0; i < 2; ++i)
        s->tasks[i] = (ipc_task_t){i + 10, i + 1, IPC_BUSY, 7, 0, capped.process_id};
    for (int i = 1; i <= 4; ++i) {
        clients[i].info.state = BLOCK;
        clients[i].space = i <= 2 ? &capped : &eligible;
        clients[i].ipc_waiting_on = &server;
        ipc_waitq_link_tail(s, &items[i]);
    }
    order = 0;
    assert(proc_ipc_wakeup(&server) == &clients[3] && order == 34);
    assert(s->wait_head == &items[1] && s->wait_tail == &items[2]);
    assert(!proc_ipc_wakeup(&server) && order == 34);
    s->tasks[1] = (ipc_task_t){0};
    --s->task_num;
    assert(proc_ipc_wakeup(&server) == &clients[1] && order == 3412);
    assert(!s->wait_head && !s->wait_tail && !locked);
    puts("PASS skip capped prefix, preserve wake budget and FIFO on release");
#endif
    printf("PASS 256 admission scenarios and wake FIFO, empty park/wake locks %d/%d\n",
           empty_park, empty_wake);
    return 0;
}
