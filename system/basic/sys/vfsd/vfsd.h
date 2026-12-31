/*
 * vfsd - virtual file system server (IPC_MULTI_TASK).
 *
 * Common types, globals and internal API shared by the split translation
 * units:
 *   node.c           node alloc/hash, tree ops, path resolving
 *   mount.c          mount table, mount/umount
 *   fd.c             fd table, open/close/dup/dup2, fsinfo snapshots
 *   waitq.c          wait queues and node event wakeup
 *   driver_async.c   async driver worker (close/dup/kids jobs), kids lazy load
 *   proc.c           process lifecycle (clone/exit/zombie, fd slot tracking)
 *   pipe.c           fd-close ref accounting (proc_file_close)
 *   handlers.c       node/mount/query IPC handlers + main dispatch
 *   proc_handlers.c  proc/block/poll IPC handlers
 *   vfsd.c           init + main()
 */
#ifndef _VFSD_H_
#define _VFSD_H_

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <sys/errno.h>
#include <sys/shm.h>
#include <pthread.h>
#include <ewoksys/ipc.h>
#include <ewoksys/ipc_serv.h>
#include <ewoksys/ipc_fast.h>
#include <ewoksys/klog.h>
#include <ewoksys/vfsc.h>
#include <ewoksys/proc.h>
#include <ewoksys/mstr.h>
#include <ewoksys/buffer.h>
#include <ewoksys/proto.h>
#include <ewoksys/fsinfo.h>
#include <ewoksys/sys.h>
#include <ewoksys/syscall.h>
#include <ewoksys/hashmap.h>
#include <ewoksys/queue.h>
#include <procinfo.h>
#include <sysinfo.h>

typedef struct vfs_node {
    struct vfs_node* father;
    struct vfs_node* first_kid; /*first child*/
    struct vfs_node* last_kid; /*last child*/
    struct vfs_node* next; /*next brother*/
    struct vfs_node* prev; /*prev brother*/
    void* data_ptr;
    uint32_t node_id;
    uint32_t kids_num;

    fsinfo_t fsinfo;

    int32_t mount_id;
    uint8_t pending_umount;
    uint8_t kids_loading;
    uint32_t refs;
    uint32_t refs_w;
    int32_t create_open_pid; /* pending open(O_CREAT) transaction on a new node */
    uint32_t create_open_uuid;
    uint32_t events; //events for poll or select
    queue_t read_wait_queue;
    queue_t write_wait_queue;
} vfs_node_t;

typedef struct {
    vfs_node_t *node;
    uint32_t flags;
    /* Open file description id: assigned once by open(), copied by
     * dup()/dup2()/fork so fds that share one file description can be
     * identified by the libc offset/flag tracking across exec. */
    uint32_t odid;
    /*
     * Tracks whether this fd owns a driver-side reference that must be
     * returned with FS_CMD_CLOSE when the fd dies without an explicit
     * user-space close. Set by vfsd_open() (open/accept create driver
     * state), by do_vfs_proc_clone() (fork sends FS_CMD_DUP per inherited
     * fd) and by vfsd_dup()/vfsd_dup2() for pipe fds (piped counts
     * descriptors, and a dup'd pipe end routinely outlives its source).
     * Same-process dup of non-pipe fds clears it: those devices rebuild
     * their per-fd state lazily from the surviving source fd.
     */
    uint32_t driver_ref;
    fsinfo_t fsinfo;
} file_t;

typedef struct {
    int32_t pid;
    uint32_t uuid;
    queue_item_t item;
    queue_t* queue;
    uint32_t node_id;
} wait_entry_t;

typedef struct {
    uint32_t uuid;
    uint32_t state;
    int32_t owner_pid;
    wait_entry_t read_waiter;
    wait_entry_t write_waiter;
    /*
     * Lazily allocated fd array (MAX_OPEN_FILE_PER_PROC file_t), NULL until
     * the task installs its first fd. Keeps the pid-indexed slot table small
     * (~100B/slot instead of ~19KB): at the 4096-task ceiling the table is
     * ~400KB instead of ~78MB, and only tasks that actually open files pay
     * the fd-array cost. Allocated by vfs_fds_ensure() on the write paths
     * (open / fork inheritance), freed in clear_zombie() at slot reap.
     * NULL reads exactly like an all-empty array: every reader guards it.
     */
    file_t* fds;
} proc_fds_t;

typedef struct {
    int32_t pid;
    uint32_t uuid;
} zombie_task_t;

typedef enum {
    DRIVER_ASYNC_JOB_NONE = 0,
    DRIVER_ASYNC_JOB_CLOSE = 1,
    DRIVER_ASYNC_JOB_DUP = 2,
    DRIVER_ASYNC_JOB_KIDS = 3,
} driver_async_job_type_t;

/*
 * Every job starts with its type and a link: the lanes in driver_async.c
 * chain jobs through the link itself, so handing a job over never allocates
 * and therefore never fails for lack of memory.
 */
typedef struct {
    driver_async_job_type_t job_type;
    void* next;
    int32_t pid;
    int32_t owner_pid;
    int32_t fd;
    file_t file;
} driver_close_task_t;

typedef struct clone_dup_ctx {
    pthread_mutex_t lock;
    int pending;
    pthread_t waiter;
    /*
     * Shared between the main IPC context and dup worker threads: the
     * bounded wait below can give up and return while a worker still
     * holds job->ctx, so the ctx must be heap-allocated and refcounted
     * instead of living on the caller's stack.
     */
    int refs;
} clone_dup_ctx_t;

typedef struct {
    driver_async_job_type_t job_type;
    void* next;
    int32_t mount_pid;
    int32_t from_pid;
    int32_t from_fd;
    int32_t dup_pid;
    int32_t dup_fd;
    uint32_t dup_uuid;
    file_t file;
    /*
     * NULL => fire-and-forget job used by VFS_PROC_CLONE so vfsd never
     * waits for a third-party driver while serving IPC.
     */
    clone_dup_ctx_t* ctx;
} driver_dup_job_t;

typedef struct {
    pthread_t thread;
    pthread_mutex_t lock;
    uint8_t started;
} driver_async_worker_t;

typedef struct {
    driver_async_job_type_t job_type;
    void* next;
    int32_t mount_pid;
    uint32_t father_node_id;
    fsinfo_t father_info;
    int32_t res;
    uint32_t num;
    fsinfo_t* infos;
} driver_kids_job_t;

#define VFSD_WAKE_TOKEN_DRIVER_ASYNC 0x56464153U
#define VFSD_WAKE_TOKEN_CLONE_DUP    0x56464450U

/*
 * Global cap on live vfs nodes. VFS_NEW_NODE(S) is open to every process
 * (mount drivers must be able to mirror their trees), so without a ceiling a
 * single peer can malloc vfsd to death one node at a time. Real trees are
 * mirrored lazily per visited directory and stay far below this.
 */
#define VFS_NODE_MAX 65536

/*
 * init.c switch_sys(1,1): once a cap policy is installed every driver in
 * init.rd runs as uid 1 ('sys'), yet still has to create its own mount point
 * (/dev/xxx, /tmp) under the root-owned "/". A logged-in user's session apps
 * do the same for their private devices (xterm's /dev/xconsole<pid>), and on
 * platforms without a cap policy (raspix) that session really runs as uid>1.
 * vfs_node_only therefore skips the father W|X check for ANY uid: it only
 * publishes an in-memory node the caller itself serves. Hijacking is still
 * blocked - overwriting an EXISTING node needs W_OK on it, and mounting needs
 * vfsd_check_mount_access() (owner or W_OK). VFS_SYS_UID marks the 'sys'
 * driver user for the ownership helpers below.
 */
#define VFS_SYS_UID 1

/*
 * fsinfo_t arrives from clients as a raw struct copy; nothing guarantees
 * name[] is NUL-terminated. Every later strcmp/strcpy/str_cpy on a stored
 * name would otherwise run off the end of the node (with an attacker-filled
 * stat/data/state there is no zero byte until deep into the neighbouring
 * fields), so terminate at every ingestion point.
 */
static inline void vfsd_fsinfo_terminate(fsinfo_t* info) {
    if(info != NULL)
        info->name[FS_NODE_NAME_MAX-1] = 0;
}

extern vfs_node_t* _vfs_root;
extern mount_t* _vfs_mounts;
extern map_t  _nodes_hash;
extern proc_fds_t* _proc_fds_table;
extern uint32_t    _max_proc_table_num;
extern queue_t     _zombie_tasks;
extern driver_async_worker_t _driver_async_worker;

/*
 * Concurrency model: vfsd runs with IPC_MULTI_TASK, so every incoming VFS
 * request is served by its own kernel-spawned worker thread and ALL state
 * above (node tree/hash, mount table, per-proc fd table, wait queues,
 * zombie queue) is shared between concurrently running handlers.
 *
 * _vfs_lock (rwlock) guards all of that shared state:
 *  - read-only handlers (get by name/node/fd, kids, mount-by-id, poll
 *    events query) take it shared;
 *  - every mutating handler takes it exclusive.
 *
 * Hard rules while holding _vfs_lock:
 *  - NEVER sleep, usleep(), proc_block_by() or wait on a driver;
 *  - NEVER issue IPC to a mount driver (FS_CMD_*): the driver can call
 *    back into vfsd (vfs_wakeup/vfs_new_nodes) and that callback lands in
 *    a DIFFERENT vfsd worker which would then deadlock on this lock while
 *    we wait for the driver's reply;
 *  - kernel syscalls (proc_info/proc_get_uuid/proc_wakeup_by/shmget/...)
 *    are fine: they never block on another user-space server.
 *
 * Nesting order (outer -> inner): _vfs_lock -> _driver_async_worker.lock ->
 * the driver health lock or a clone_dup_ctx.lock (never both, and neither
 * ever wraps another lock); the kids results lock is a leaf taken on its
 * own. The driver dispatcher and the kids threads
 * take those inner locks WITHOUT ever holding _vfs_lock at the same time;
 * where they need _vfs_lock (is this dup / this listing still wanted) they
 * take it alone.
 *
 * Outbound driver IPC always runs OUTSIDE _vfs_lock and is always bounded:
 * a mount driver is just another process, and one that is disabled, busy
 * for good or simply silent must cost its own clients a failed operation,
 * never a parked vfsd thread (see driver_async.c). Only the system's drivers are
 * waited for at all; anybody else's get their requests offered, not waited
 * on. Node access across an unlock is re-validated by node_id.
 */
extern pthread_rwlock_t _vfs_lock;

/* ---- node.c ---- */
extern uint32_t vfs_get_node_id(vfs_node_t* node);
extern vfs_node_t* vfsd_new_node(void); /* caller must hold _vfs_lock (write) */
extern vfs_node_t* vfs_get_node_by_id(uint32_t node_id);
/*
 * Corruption containment (see node.c): true only for pointers inside the live
 * libc heap range. Callers must treat false as "this fd slot/node pointer is
 * corrupt": neutralize the slot (memset / NULL) and fail the single operation,
 * never follow the pointer. Recorded on the miyoo boot hang where a smashed
 * fds[].node (0x4FBC0000) otherwise took vfsd down via data abort.
 */
extern bool vfs_valid_node_ptr(const void* p);
extern void vfsd_note_corruption(const char* where, int32_t pid, int32_t fd,
        const void* bad);
extern int32_t vfs_add_node(int32_t pid, vfs_node_t* father, vfs_node_t* node);
extern void vfs_remove(int32_t pid, vfs_node_t* node);
extern int32_t vfsd_del_node(vfs_node_t* node);
extern int32_t set_node_info(int32_t pid, vfs_node_t* node, fsinfo_t* info);
extern void vfsd_fullname(vfs_node_t* node, char* out, uint32_t out_sz);
extern vfs_node_t* vfs_find_kid_raw(vfs_node_t* father, const char* name);
extern bool vfs_resolve_path(const char* name, uint32_t* node_id_out);
extern int vfsd_check_access(int pid, fsinfo_t* info, int mode);
extern int vfsd_check_owner(int pid, const fsinfo_t* info);
extern int vfsd_is_sys(int pid);

/* ---- mount.c ---- */
extern int32_t get_mount_pid(vfs_node_t* node);
extern int32_t vfsd_get_mount_by_id(int32_t id, mount_t* mount);
extern void vfsd_mounts_init(void);
extern int32_t vfsd_check_mount_access(int32_t pid, vfs_node_t* org);
extern int32_t vfsd_mount(int32_t pid, vfs_node_t* org, vfs_node_t* node, const char* desc);
extern void vfs_try_finish_umount(vfs_node_t* node);
extern void vfsd_umount(int32_t pid, vfs_node_t* node);
extern void vfs_umount_by_pid(int32_t pid);

/* ---- fd.c ---- */
extern int32_t vfs_fd_owner_pid(int32_t pid);
/* caller must hold _vfs_lock (write); NULL on OOM */
extern file_t* vfs_fds_ensure(proc_fds_t* slot);
extern file_t* vfs_get_file(int32_t pid, int32_t fd);
extern file_t* vfs_check_fd(int32_t pid, int32_t fd);
extern int32_t vfsd_open(int32_t pid, vfs_node_t* node, int32_t flags);
extern uint32_t vfsd_new_odid(void);
extern vfs_node_t* vfs_open_announimous(int32_t pid, vfs_node_t* node);
extern vfs_node_t* vfsd_get_by_fd(int32_t pid, int32_t fd);
extern int32_t vfsd_close(int32_t pid, int32_t owner_hint, int32_t fd);
extern vfs_node_t* vfsd_dup(int32_t pid, int32_t from, int32_t *ret);
extern vfs_node_t* vfsd_dup2(int32_t pid, int32_t from, int32_t to,
        driver_close_task_t** pipe_victim);
extern void vfs_fill_node_fsinfo(vfs_node_t* node, fsinfo_t* out);
extern int32_t vfs_fill_file_fsinfo(file_t* file, fsinfo_t* out);
extern fsinfo_t* vfs_get_kids(uint32_t node_id, uint32_t* num);

/* ---- waitq.c ---- */
extern wait_entry_t* get_wait_entry(int32_t pid, bool wr);
extern void wait_queue_remove_entry(wait_entry_t* waiter);
extern wait_entry_t* wait_queue_pop(queue_t* q);
extern void wakeup_proc(wait_entry_t* waiter, vfs_node_t* node, int32_t events);
extern void enqueue_waiter(queue_t* q, int32_t pid, uint32_t uuid, bool wr, uint32_t node_id);
extern void do_node_wakeup(vfs_node_t* node, int events);
extern int32_t get_tracked_owner_pid(int32_t pid);

/* ---- driver_async.c ---- */
extern void start_driver_async_worker(void);
extern void enqueue_driver_close_task(driver_close_task_t* task);
extern int vfs_driver_close(int32_t pid, int32_t owner_pid, int32_t fd, file_t* file);
extern void driver_async_forget_pid(int32_t pid);
extern int vfs_driver_dup_now(int32_t mount_pid, int32_t from_pid, int32_t from_fd,
        int32_t dup_pid, int32_t dup_fd, const file_t* file);
extern int vfs_driver_dup_clone(int32_t mount_pid, int32_t from_pid, int32_t from_fd,
        int32_t dup_pid, int32_t dup_fd, const file_t* file, uint64_t since);
extern uint64_t driver_clock(void);
extern bool driver_trusted(int32_t pid);
extern bool driver_log_due(uint32_t* kept);
extern int vfs_driver_dup(int32_t from_pid, int32_t from_fd,
        int32_t dup_pid, int32_t dup_fd, file_t* file);
extern void vfs_clear_fd_driver_ref(int32_t pid, int32_t fd, const vfs_node_t* node);
extern bool queue_driver_dup_job(clone_dup_ctx_t* ctx, int32_t mount_pid,
        int32_t from_pid, int32_t from_fd,
        int32_t dup_pid, int32_t dup_fd, file_t* file);
extern clone_dup_ctx_t* clone_dup_ctx_create(void);
extern void clone_dup_ctx_unref(clone_dup_ctx_t* ctx);
extern void clone_dup_ctx_wait(clone_dup_ctx_t* ctx, uint64_t since);
extern void vfs_drain_driver_kids_results(void);
extern void vfs_ensure_kids_loaded(uint32_t node_id);

/* ---- proc.c ---- */
extern void vfs_track_task_slot(int32_t pid);
extern void clear_pending_zombies(void* p);
extern void do_vfs_proc_exit(int32_t pid, proto_t* in);
extern void remove_zombie_task(int32_t pid, uint32_t uuid);
extern void clear_zombie(int32_t cpid);

/* ---- pipe.c ---- */
extern void proc_file_close(int pid, int fd, file_t* file);

/* ---- proc_handlers.c ---- */
extern void do_vfs_proc_clone(int32_t pid, proto_t* in);
extern void do_vfs_block(int32_t pid, proto_t* in);
extern void do_vfs_wakeup(int32_t pid, proto_t* in);
extern void do_vfs_unblock(int32_t pid, proto_t* in);
extern void do_vfs_get_poll_events(int32_t pid, proto_t* in, proto_t* out);
extern void do_vfs_clear_poll_events(int32_t pid, proto_t* in, proto_t* out);
/* register-fastpath word cores (shared by the proto wrappers above) */
extern void do_vfs_block_words(int32_t pid, int node_id, int events);
extern void do_vfs_wakeup_words(int node_id, int events);
extern void do_vfs_unblock_words(int32_t pid, int node_id);
extern uint32_t do_vfs_get_poll_events_words(int32_t pid, uint32_t node_id);
extern int do_vfs_clear_poll_events_words(int32_t pid, uint32_t node_id, uint32_t events);

/* ---- handlers.c ---- */
extern void handle(int pid, int cmd, proto_t* in, proto_t* out, void* p);
extern void handle_fast(uint32_t uid, void* p,
    ewokos_addr_t w0, ewokos_addr_t w1, ewokos_addr_t w2, ewokos_addr_t w3,
    int32_t call_id, int32_t client_pid);

#endif
