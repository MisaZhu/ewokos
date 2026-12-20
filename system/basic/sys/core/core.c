#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <stdarg.h>
#include <sys/errno.h>
#include <ewoksys/mstr.h>
#include <ewoksys/ipc.h>
#include <ewoksys/ipc_serv.h>
#include <ewoksys/proc.h>
#include <ewoksys/syscall.h>
#include <ewoksys/sys.h>
#include <ewoksys/core.h>
#include <ewoksys/vfsc.h>
#include <ewoksys/proc.h>
#include <ewoksys/klog.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/ipc_serv.h>
#include <sysinfo.h>
#include <kevent.h>
#include <procinfo.h>
#include <ewoksys/hashmap.h>

typedef struct {
    str_t* cwd;	
    map_t envs;
} proc_info_t;

static proc_info_t *_proc_info_table = NULL;
static uint32_t _max_proc_table_num = 0;

static void core_init(void) {
    int32_t i;

    sys_info_t sysinfo;
    sys_get_sys_info(&sysinfo);
    _max_proc_table_num = sysinfo.max_task_num;
    _proc_info_table = (proc_info_t*)malloc(_max_proc_table_num*sizeof(proc_info_t));
    if(_proc_info_table == NULL) {
        /* Out of memory at boot: force every handler's bounds check to reject
         * (any pid >= 0 == _max_proc_table_num) rather than index a NULL table.
         * core stays alive; the system has no memory to serve anything anyway. */
        _max_proc_table_num = 0;
        return;
    }

    for(i = 0; i<_max_proc_table_num; i++) {
        _proc_info_table[i].cwd = str_new("/");
        _proc_info_table[i].envs = hashmap_new(16);
    }
}

/*
 * One registered ipc server. Besides the owner pid we keep the owner's proc
 * uuid so re-registration can tell "the same live owner refreshing its id" and
 * "a legitimate restart after the owner died" apart from "a rogue process
 * hijacking a live server's id" (see do_ipc_serv_reg).
 */
typedef struct {
    int32_t  pid;
    uint32_t uuid;
} ipc_serv_t;

static map_t _ipc_servs = NULL; //registered ipc servers, keyed by id

/* the recorded owner still runs: its slot holds the generation we stored */
static bool ipc_serv_alive(const ipc_serv_t* v) {
    return v != NULL && proc_check_uuid(v->pid, v->uuid) != 0;
}

static int get_ipc_serv(const char* key) {
    ipc_serv_t *v;
    if(_ipc_servs == NULL || key == NULL)
        return -1;
    if(hashmap_get(_ipc_servs, key, (void**)&v) != MAP_OK || v == NULL) {
        return -1;
    }
    /* The owner is gone, or its pid went to another process since: handing
     * the pid out would send the client's requests to a stranger. */
    if(!ipc_serv_alive(v))
        return -1;
    return v->pid;
}

static void do_ipc_serv_get(proto_t* in, proto_t* out) {
    const char* ks_id = proto_read_str(in);
    if(ks_id == NULL || ks_id[0] == 0) {
        PF->addi(out, -1);
        return;
    }
    PF->addi(out, get_ipc_serv(ks_id));
}

/*
 * Only a handful of real ipc servers exist (vfs/log/sessiond/splashd) and a
 * server id is a short dotted name. Bound the id length, the number of
 * distinct ids and the number one process may hold, so a malicious client
 * cannot register unlimited unique ids (or an absurdly long one) and exhaust
 * core's heap, nor fill the table and keep the real servers out - core must
 * stay alive and useful no matter what any other process does.
 */
#define IPC_SERV_MAX            64
#define IPC_SERV_ID_MAX         64
#define IPC_SERV_PER_OWNER_MAX  8

typedef struct {
    int32_t pid;                  /* in: the owner to count ids for */
    int32_t owned;                /* out: ids it holds */
    bool    dead;                 /* out: an id whose owner is gone ... */
    char    key[IPC_SERV_ID_MAX]; /* ... and its name */
} ipc_serv_scan_t;

static int ipc_serv_scan(map_t map, const char* key, any_t data, any_t arg) {
    (void)map;
    ipc_serv_scan_t* scan = (ipc_serv_scan_t*)arg;
    ipc_serv_t* v = (ipc_serv_t*)data;
    if(key == NULL || v == NULL)
        return MAP_OK;
    if(ipc_serv_alive(v)) {
        if(v->pid == scan->pid)
            scan->owned++;
    }
    else if(!scan->dead && strlen(key) < IPC_SERV_ID_MAX) {
        strcpy(scan->key, key);
        scan->dead = true;
    }
    return MAP_OK;
}

/*
 * Drop the ids whose owner is gone and return how many pid holds. Nothing
 * else removes a dead owner's id (it used to stay until somebody registered
 * the same name), so dead ones could pile up to IPC_SERV_MAX and lock every
 * later server out. The map is not changed while it is being walked: one
 * dead id is picked per walk and removed afterwards.
 */
static int32_t ipc_serv_purge(int32_t pid) {
    ipc_serv_scan_t scan;
    while(true) {
        memset(&scan, 0, sizeof(scan));
        scan.pid = pid;
        hashmap_iterate(_ipc_servs, ipc_serv_scan, &scan);
        if(!scan.dead)
            break;
        ipc_serv_t* v = NULL;
        if(hashmap_get(_ipc_servs, scan.key, (void**)&v) != MAP_OK ||
                hashmap_remove(_ipc_servs, scan.key) != MAP_OK)
            break; /* cannot get rid of it: do not walk forever */
        if(v != NULL)
            free(v);
    }
    return scan.owned;
}

static void do_ipc_serv_reg(int pid, proto_t* in, proto_t* out) {
    const char* ks_id = proto_read_str(in);
    if(_ipc_servs == NULL || ks_id == NULL || ks_id[0] == 0 ||
            strlen(ks_id) >= IPC_SERV_ID_MAX) {
        PF->addi(out, -1);
        return;
    }

    /* an owner that cannot be told from a dead one must not hold an id */
    uint32_t uuid = (pid >= 0) ? proc_get_uuid(pid) : 0;
    if(uuid == 0) {
        PF->addi(out, -1);
        return;
    }

    int32_t owned = ipc_serv_purge(pid);

    /* Update in place when the id already exists: hashmap_put() overwrites the
     * stored value pointer WITHOUT freeing the old one, so re-registering via
     * put would leak the record every time (a slow heap-exhaustion DoS). */
    ipc_serv_t* v;
    if(hashmap_get(_ipc_servs, ks_id, (void**)&v) == MAP_OK && v != NULL) {
        /*
         * The id is owned. A DIFFERENT process may take it over only once the
         * recorded owner is gone: proc_check_uuid() returns non-zero solely
         * while slot v->pid still holds generation v->uuid, and 0 once that
         * proc died or the pid was reused by a new generation. This blocks a
         * rogue process from hijacking e.g. "ipc_serv.vfs" (and so receiving
         * core's forwarded VFS_PROC_EXIT/CLONE events) while still letting a
         * crashed server's replacement re-register the same id.
         */
        bool mine = (v->pid == pid && v->uuid == uuid);
        if(!mine && (ipc_serv_alive(v) || owned >= IPC_SERV_PER_OWNER_MAX)) {
            PF->addi(out, -1);
            return;
        }
        v->pid = pid;
        v->uuid = uuid;
        PF->addi(out, 0);
        return;
    }

    if(owned >= IPC_SERV_PER_OWNER_MAX ||
            hashmap_length(_ipc_servs) >= IPC_SERV_MAX) {
        PF->addi(out, -1);
        return;
    }

    v = (ipc_serv_t*)malloc(sizeof(ipc_serv_t));
    if(v == NULL) {          /* OOM: must NOT write through NULL */
        PF->addi(out, -1);
        return;
    }
    v->pid = pid;
    v->uuid = uuid;
    if(hashmap_put(_ipc_servs, ks_id, v) != MAP_OK) {
        free(v);             /* put failed (rehash/key-dup OOM): don't leak v */
        PF->addi(out, -1);
        return;
    }
    PF->addi(out, 0);
}

static void do_ipc_serv_unreg(int pid, proto_t* in, proto_t* out) {
    const char* ks_id = proto_read_str(in);
    if(_ipc_servs == NULL || ks_id == NULL || ks_id[0] == 0) {
        PF->addi(out, -1);
        return;
    }

    ipc_serv_t *v;
    if(hashmap_get(_ipc_servs, ks_id, (void**)&v) != MAP_OK || v == NULL) {
        PF->addi(out, -1);
        return;
    }

    if(v->pid != pid) {
        PF->addi(out, -1);
        return;
    }

    hashmap_remove(_ipc_servs, ks_id);
    free(v);
    PF->addi(out, 0);
}

static void do_proc_get_cwd(int pid, proto_t* out) {
    PF->addi(out, -1);
    if(pid < 0 || pid >= _max_proc_table_num)
        return;
    str_t* cwd = _proc_info_table[pid].cwd;
    /* CS(NULL) would deref NULL if the boot-time str_new("/") ever failed;
     * adds() maps a NULL string to "", so hand NULL through safely. */
    PF->clear(out)->addi(out, 0)->adds(out, cwd == NULL ? NULL : CS(cwd));
}

/*
 * The cwd is kept as the process hands it over; core does not look it up.
 * It used to ask vfsd, from inside this handler, whether the name exists and
 * may be entered - and core serves one request at a time, so a vfsd that was
 * slow to answer held up every other process's request to core with it.
 * chdir() does that lookup itself now, before it calls: the wait is the
 * caller's own. Nothing is given away by not checking here: a cwd is only
 * read back by its own process (and its children) to expand relative names,
 * and whatever name it builds from it goes through vfsd's checks when used.
 */
static void do_proc_set_cwd(int pid, proto_t* in, proto_t* out) {
    PF->addi(out, -1);
    if(pid < 0 || pid >= _max_proc_table_num)
        return;

    const char* s = proto_read_str(in);
    /* a cwd is an absolute path: anything longer than vfsd's path limit can
     * never resolve, so refuse it up front instead of copying an arbitrary blob */
    if(s == NULL || s[0] != '/' || strlen(s) >= FS_FULL_NAME_MAX) {
        PF->addi(out, EINVAL);
        return;
    }

    proc_info_t* info = &_proc_info_table[pid];
    if(info->cwd == NULL) /* the boot-time str_new("/") failed for this slot */
        info->cwd = str_new(s);
    else if(str_cpy(info->cwd, s) == NULL) {
        PF->addi(out, ENOMEM);
        return;
    }
    if(info->cwd == NULL) {
        PF->addi(out, ENOMEM);
        return;
    }
    PF->clear(out)->addi(out, 0);
}

static str_t* env_get(map_t envs, const char* key) {
    if(envs == NULL || key == NULL)
        return NULL;
    str_t* ret = NULL;
    if(hashmap_get(envs, key, (void**)&ret) == MAP_OK) {
        return ret;
    }
    return NULL;
}

/*
 * Per-process environment limits. Every process may set any number of
 * variables of any length via CORE_CMD_SET_ENV; unbounded, a single peer can
 * grow core's heap without limit (and core must never die). The caps are far
 * above anything the shell/login/session actually export.
 */
#define ENV_NUM_MAX   256
#define ENV_KEY_MAX   256
#define ENV_VAL_MAX   4096

static void set_env(map_t envs, const char* key, const char* val) {
    if(envs == NULL || key == NULL || val == NULL)
        return;
    if(key[0] == 0 || strlen(key) >= ENV_KEY_MAX || strlen(val) >= ENV_VAL_MAX)
        return;
    str_t* v = env_get(envs, key);
    if(v != NULL) {
        str_cpy(v, val);
    }
    else {
        if(hashmap_length(envs) >= ENV_NUM_MAX)
            return;
        v = str_new(val);
        if(v != NULL) {
            if(hashmap_put(envs, key, v) != MAP_OK)
                str_free(v);   /* put failed (OOM): don't leak the value */
        }
    }
}

static void do_proc_set_env(int pid, proto_t* in, proto_t* out) {
    PF->addi(out, -1);
    if(pid < 0 || pid >= _max_proc_table_num)
        return;
    /* hashmap_new() failed when the slot was last reset: try again now
     * rather than leave it without an environment for good */
    if(_proc_info_table[pid].envs == NULL)
        _proc_info_table[pid].envs = hashmap_new(16);
    if(_proc_info_table[pid].envs == NULL)
        return;
    const char* key = proto_read_str(in);
    const char* val = proto_read_str(in);

    set_env(_proc_info_table[pid].envs, key, val);
    PF->clear(out)->addi(out, 0);
}

static int get_envs(map_t map, const char* key, any_t data, any_t arg) {
    (void)map;
    proto_t* out = (proto_t*)arg;
    str_t* v = (str_t*)data;

    if(key == NULL || v == NULL || out == NULL)
        return MAP_OK;
    PF->adds(out, key)->adds(out, v->cstr);
    return MAP_OK;
}

static void do_proc_get_envs(int pid, proto_t* out) {
    PF->addi(out, -1);
    if(pid < 0 || pid >= _max_proc_table_num)
        return;
    if(_proc_info_table[pid].envs == NULL) {
        PF->clear(out)->addi(out, 0);
        return;
    }

    PF->clear(out)->addi(out, hashmap_length(_proc_info_table[pid].envs));
    hashmap_iterate(_proc_info_table[pid].envs, get_envs, out);
}

static void do_proc_get_env(int pid, proto_t* in, proto_t* out) {
    PF->addi(out, -1);
    if(pid < 0 || pid >= _max_proc_table_num)
        return;
    if(_proc_info_table[pid].envs == NULL)
        return;
    const char* key = proto_read_str(in);
    str_t* v = env_get(_proc_info_table[pid].envs, key);
    if(v == NULL) {
        return;
    }
    PF->clear(out)->addi(out, 0)->adds(out, v->cstr);
}

static int copy_envs(map_t map, const char* key, any_t data, any_t arg) {
    (void)map;
    map_t to = (map_t)arg;
    str_t* v = (str_t*)data;
    if(to == NULL || key == NULL || v == NULL)
        return MAP_OK;
    set_env(to, key, v->cstr);
    return MAP_OK;
}

static int free_envs(map_t map, const char* key, any_t data, any_t arg) {
    (void)map;
    (void)key;
    str_t* v = (str_t*)data;
    if(v != NULL) {
        str_free(v);
    }
    return MAP_OK;
}

static void do_proc_clone(int fpid, int cpid) {
    if(fpid < 0 || fpid >= _max_proc_table_num ||
            cpid < 0 || cpid >= _max_proc_table_num)
        return;

    if(_proc_info_table[fpid].cwd != NULL) {
        const char* cwd = CS(_proc_info_table[fpid].cwd);
        if(_proc_info_table[cpid].cwd == NULL)
            _proc_info_table[cpid].cwd = str_new(cwd);
        else if(str_cpy(_proc_info_table[cpid].cwd, cwd) == NULL && cwd != NULL && cwd[0] != 0)
            str_cpy(_proc_info_table[cpid].cwd, "/"); /* not the slot's last owner's */
    }

    if(_proc_info_table[cpid].envs != NULL) {
        hashmap_iterate(_proc_info_table[cpid].envs, free_envs, NULL);
        hashmap_free(_proc_info_table[cpid].envs);
    }
    _proc_info_table[cpid].envs = hashmap_new(16);

    if(_proc_info_table[fpid].envs != NULL && _proc_info_table[cpid].envs != NULL) {
        hashmap_iterate(_proc_info_table[fpid].envs, copy_envs, _proc_info_table[cpid].envs);
    }
}

static void handle_ipc(int pid, int cmd, proto_t* in, proto_t* out, void* p) {
    (void)p;
    pid = proc_getpid(pid);

    switch(cmd) {
    case CORE_CMD_IPC_SERV_REG: //regiester ipc_server pid
        do_ipc_serv_reg(pid, in, out);
        return;
    case CORE_CMD_IPC_SERV_UNREG: //unregiester ipc_server pid
        do_ipc_serv_unreg(pid, in, out);
        return;
    case CORE_CMD_IPC_SERV_GET: //get ipc_server pid
        do_ipc_serv_get(in, out);
        return;
    case CORE_CMD_SET_CWD:
        do_proc_set_cwd(pid, in, out);
        return;
    case CORE_CMD_GET_CWD:
        do_proc_get_cwd(pid, out);
        return;
    case CORE_CMD_SET_ENV:
        do_proc_set_env(pid, in, out);
        return;
    case CORE_CMD_GET_ENV:
        do_proc_get_env(pid, in, out);
        return;
    case CORE_CMD_GET_ENVS:
        do_proc_get_envs(pid, out);
        return;
    }
}

/*----kernel event -------*/

/*
 * Calling out of core.
 *
 * main() runs handle_event() with core's IPC service disabled and opens it
 * again only around a call to another server, so core's own clients are
 * served while it waits. A request served then runs ON this very context,
 * at whatever instruction it had reached - and core has no malloc lock (it
 * has no threads). Between ipc_enable() and ipc_disable() this context must
 * therefore be neither inside the allocator nor half way through one of
 * core's tables. The calls here take a request put together beforehand, use
 * IPC_NO_WAIT attempts (the kernel never parks core on the peer, so the
 * budget really is the longest core stays) and have the kernel drop the
 * reply instead of copying it out, which could need a bigger buffer.
 *
 * The peer is not trusted to answer: it may be stuck on a driver, or be
 * whoever registered the id after the real one died. Once a notify ran out
 * of budget the next ones only get a short one until one is answered, so a
 * silent vfsd costs core a quarter of a second per fork/exit, not two.
 */
#define CORE_VFS_BUDGET_US       2000000U
#define CORE_VFS_BUDGET_SLOW_US  250000U
#define CORE_LOG_BUDGET_US       200000U

/* 0: answered, IPC_ERROR_RETRY: the budget ran out, other negative: cannot */
static int core_call_bounded(int pid, int cmd, const proto_t* data, uint32_t budget_usec) {
    ipc_poll_t poll = {0, 0};
    uint32_t waited = 0;
    int ipc_id;

    while(true) {
        ipc_id = ipc_call_try(pid, cmd, data, true);
        if(ipc_id >= 0)
            break;
        if(ipc_id != IPC_ERROR_RETRY)
            return ipc_id;
        if(waited >= budget_usec)
            return IPC_ERROR_RETRY;
        waited += ipc_poll_pause(&poll);
    }

    poll.tries = 0;
    poll.step = 0;
    while(true) {
        /* no package to copy the reply into: the kernel just drops it */
        int res = syscall3(SYS_IPC_GET_RETURN, (ewokos_addr_t)pid,
                (ewokos_addr_t)ipc_id, (ewokos_addr_t)0);
        if(res == 0)
            return 0;
        if(res != -1)
            return IPC_ERROR_NO_READY;
        if(waited >= budget_usec)
            return IPC_ERROR_RETRY;
        waited += ipc_poll_pause(&poll);
    }
}

static bool _vfs_slow = false; /* the last notify to vfsd ran out of budget */

/* called with core's IPC service disabled, returns with it disabled */
static int core_notify_vfs(int vfs_pid, int cmd, const proto_t* data) {
    uint32_t budget = _vfs_slow ? CORE_VFS_BUDGET_SLOW_US : CORE_VFS_BUDGET_US;
    ipc_enable();
    int rc = core_call_bounded(vfs_pid, cmd, data, budget);
    ipc_disable();
    _vfs_slow = (rc == IPC_ERROR_RETRY);
    return rc;
}

/*
 * Exits vfsd has not confirmed. An exit vfsd never hears of leaves the dead
 * process's fds open in it: the far end of its pipes never sees EOF and
 * whoever reads there waits forever. When the notify runs out of budget core
 * cannot tell whether vfsd took it, so the pid is remembered and told again
 * later; vfsd ignores an exit for a slot it already cleared (or that belongs
 * to a newer process by then), which makes telling twice harmless. One bit
 * per pid, so it cannot grow.
 */
#define EXIT_RESEND_BURST 16

static uint32_t* _exit_pending = NULL;
static uint32_t  _exit_pending_num = 0;
static uint32_t  _exit_pending_next = 0;

static void exit_pending_init(void) {
    /* no memory for it: exits are told once, as before */
    if(_max_proc_table_num > 0)
        _exit_pending = (uint32_t*)calloc((_max_proc_table_num + 31) / 32, sizeof(uint32_t));
}

static void exit_pending_set(int pid, bool pending) {
    if(_exit_pending == NULL || pid < 0 || pid >= _max_proc_table_num)
        return;
    uint32_t* w = &_exit_pending[pid >> 5];
    uint32_t bit = 1U << (pid & 31);
    if(pending && (*w & bit) == 0) {
        *w |= bit;
        _exit_pending_num++;
    }
    else if(!pending && (*w & bit) != 0) {
        *w &= ~bit;
        _exit_pending_num--;
    }
}

/* called with core's IPC service disabled */
static void exit_pending_flush(void) {
    if(_exit_pending == NULL || _exit_pending_num == 0)
        return;

    int vfs_pid = get_ipc_serv(IPC_SERV_VFS);
    for(int n = 0; n < EXIT_RESEND_BURST && _exit_pending_num > 0; n++) {
        int pid = -1;
        for(uint32_t i = 0; i < _max_proc_table_num; i++) {
            uint32_t at = (_exit_pending_next + i) % _max_proc_table_num;
            if((_exit_pending[at >> 5] & (1U << (at & 31))) != 0) {
                pid = (int)at;
                break;
            }
        }
        if(pid < 0) { /* the count and the bits disagree: trust the bits */
            _exit_pending_num = 0;
            return;
        }
        _exit_pending_next = ((uint32_t)pid + 1) % _max_proc_table_num;

        int rc = IPC_ERROR_NO_READY;
        if(vfs_pid > 0) {
            proto_t data;
            PF->init(&data)->addi(&data, pid);
            _vfs_slow = true; /* telling again never gets the long budget */
            rc = core_notify_vfs(vfs_pid, VFS_PROC_EXIT, &data);
            PF->clear(&data);
        }
        if(rc == IPC_ERROR_RETRY)
            return; /* still not answering: later */
        exit_pending_set(pid, false); /* told, or nobody left to tell */
    }
}

static void do_proc_created(kevent_t* kev) {
    int fpid = kev->data[0];
    int cpid = kev->data[1];

    int pid = get_ipc_serv(IPC_SERV_VFS);
    if(pid > 0) {
        proto_t data;
        PF->init(&data)->addi(&data, fpid)->addi(&data, cpid);
        int rc = core_notify_vfs(pid, VFS_PROC_CLONE, &data);
        PF->clear(&data);
        if(rc == 0)
            exit_pending_set(cpid, false); /* the clone cleared what the pid's last owner left */
        else
            klog("core: vfsd clone notify gave up fpid=%d cpid=%d rc=%d, "
                    "releasing fork pair (vfsd completes async)\n", fpid, cpid, rc);
    }
    do_proc_clone(fpid, cpid);
    /* Release the fork pair with the clone token they parked on; a
     * generic wake would be latched, not delivered (scoped park). */
    proc_wakeup_by(cpid, cpid);
    proc_wakeup_by(fpid, cpid);
}

static void do_proc_exit(kevent_t* kev) {
    int pid = kev->data[0];
    int vfs_pid = get_ipc_serv(IPC_SERV_VFS);
    if(vfs_pid > 0) {
        proto_t data;
        PF->init(&data)->addi(&data, pid);
        int rc = core_notify_vfs(vfs_pid, VFS_PROC_EXIT, &data);
        PF->clear(&data);
        exit_pending_set(pid, rc == IPC_ERROR_RETRY);
        if(rc != 0)
            klog("core: vfsd exit notify gave up pid=%d rc=%d%s\n", pid, rc,
                    rc == IPC_ERROR_RETRY ? " (will tell it again)" : "");
    }

    if(pid >= 0 && pid < _max_proc_table_num && _proc_info_table[pid].envs != NULL) {
        hashmap_iterate(_proc_info_table[pid].envs, free_envs, NULL);
        hashmap_free(_proc_info_table[pid].envs);
        /* NULL when out of memory: do_proc_set_env()/do_proc_clone() retry */
        _proc_info_table[pid].envs = hashmap_new(16);
    }
}

static const char* core_dump_reason_str(uint32_t reason) {
    switch(reason) {
    case KEV_CORE_DUMP_UNDEF:    return "undef-instruction";
    case KEV_CORE_DUMP_PREFETCH: return "prefetch-abort";
    case KEV_CORE_DUMP_DATA:     return "data-abort";
    default:                     return "unknown";
    }
}

/* bounded vsnprintf appender: returns the new write offset, clamped to cap-1 */
static int dump_appendf(char* buf, int cap, int off, const char* fmt, ...) {
    if(off < 0 || off >= cap-1)
        return off < 0 ? 0 : off;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf+off, cap-off, fmt, ap);
    va_end(ap);
    if(n < 0)
        return off;
    off += n;
    if(off > cap-1)
        off = cap-1;
    return off;
}

/*
 * A user proc died from an exception. The kernel already tore the proc down, so
 * its procinfo may be gone; textualize the crash snapshot (header plus the full
 * arch register file, mirroring the kernel's dump_ctx) and hand it straight to
 * logd (CTRL_WRITE) instead of opening /dev/log.
 */
static void do_proc_core_dump(kevent_t* kev) {
    kev_core_dump_t* d = &kev->core_dump;

    int logd_pid = get_ipc_serv(IPC_SERV_LOG);
    if(logd_pid <= 0)
        return;

    char buf[2048];
    int cap = (int)sizeof(buf);
    int off = dump_appendf(buf, cap, 0,
            "[coredump] pid=%d(%s) core=%u reason=%s status=0x%x fault=0x%llx pc=0x%llx sp=0x%llx\n",
            d->pid, d->cmd, d->core, core_dump_reason_str(d->reason), d->status,
            (unsigned long long)d->fault_addr,
            (unsigned long long)d->pc,
            (unsigned long long)d->sp);

#if defined(__aarch64__)
    off = dump_appendf(buf, cap, off, "pc=0x%llx spsr=0x%llx sp=0x%llx lr=0x%llx\n",
            (unsigned long long)d->regs.aarch64.pc,
            (unsigned long long)d->regs.aarch64.spsr_el1,
            (unsigned long long)d->regs.aarch64.sp,
            (unsigned long long)d->regs.aarch64.lr);
    for(int i=0; i<30; i++) {
        if(i > 0 && i%4 == 0)
            off = dump_appendf(buf, cap, off, "\n");
        off = dump_appendf(buf, cap, off, "x%02d=0x%llx ", i,
                (unsigned long long)d->regs.aarch64.gpr[i]);
    }
    off = dump_appendf(buf, cap, off, "\n");
#elif defined(__arm__)
    off = dump_appendf(buf, cap, off, "cpsr=0x%x pc=0x%x sp=0x%x lr=0x%x\n",
            (unsigned int)d->regs.arm.cpsr,
            (unsigned int)d->regs.arm.pc,
            (unsigned int)d->regs.arm.sp,
            (unsigned int)d->regs.arm.lr);
    for(int i=0; i<13; i++) {
        if(i > 0 && i%4 == 0)
            off = dump_appendf(buf, cap, off, "\n");
        off = dump_appendf(buf, cap, off, "r%d=0x%x ", i,
                (unsigned int)d->regs.arm.gpr[i]);
    }
    off = dump_appendf(buf, cap, off, "\n");
#elif defined(__x86_64__) || defined(__i386__)
    off = dump_appendf(buf, cap, off, "cr2=0x%llx trap=0x%llx err=0x%llx\n",
            (unsigned long long)d->regs.x86.cr2,
            (unsigned long long)d->regs.x86.trap_no,
            (unsigned long long)d->regs.x86.err_code);
    off = dump_appendf(buf, cap, off, "pc=0x%llx lr=0x%llx sp=0x%llx cs=0x%llx ss=0x%llx flags=0x%llx\n",
            (unsigned long long)d->regs.x86.pc,
            (unsigned long long)d->regs.x86.lr,
            (unsigned long long)d->regs.x86.sp,
            (unsigned long long)d->regs.x86.cs,
            (unsigned long long)d->regs.x86.ss,
            (unsigned long long)d->regs.x86.rflags);
    {
        static const char* xnames[15] = {
            "rdi","rsi","rdx","rcx","r8","r9","rax","rbx",
            "rbp","r10","r11","r12","r13","r14","r15"
        };
        for(int i=0; i<15; i++) {
            if(i > 0 && i%4 == 0)
                off = dump_appendf(buf, cap, off, "\n");
            off = dump_appendf(buf, cap, off, "%s=0x%llx ", xnames[i],
                    (unsigned long long)d->regs.x86.gpr[i]);
        }
    }
    off = dump_appendf(buf, cap, off, "\n");
#elif defined(__riscv)
    off = dump_appendf(buf, cap, off, "pc=0x%lx ra=0x%lx sp=0x%lx gp=0x%lx tp=0x%lx\n",
            d->regs.riscv.pc, d->regs.riscv.ra, d->regs.riscv.sp,
            d->regs.riscv.gp, d->regs.riscv.tp);
    off = dump_appendf(buf, cap, off, "t0=0x%lx t1=0x%lx t2=0x%lx s0=0x%lx s1=0x%lx\n",
            d->regs.riscv.t0, d->regs.riscv.t1, d->regs.riscv.t2,
            d->regs.riscv.s0, d->regs.riscv.s1);
    for(int i=0; i<8; i++)
        off = dump_appendf(buf, cap, off, "a%d=0x%lx ", i, d->regs.riscv.gpr[i]);
    off = dump_appendf(buf, cap, off, "\n");
    off = dump_appendf(buf, cap, off,
            "s2=0x%lx s3=0x%lx s4=0x%lx s5=0x%lx s6=0x%lx s7=0x%lx\n",
            d->regs.riscv.s2, d->regs.riscv.s3, d->regs.riscv.s4,
            d->regs.riscv.s5, d->regs.riscv.s6, d->regs.riscv.s7);
    off = dump_appendf(buf, cap, off,
            "s8=0x%lx s9=0x%lx s10=0x%lx s11=0x%lx t3=0x%lx t4=0x%lx t5=0x%lx t6=0x%lx\n",
            d->regs.riscv.s8, d->regs.riscv.s9, d->regs.riscv.s10, d->regs.riscv.s11,
            d->regs.riscv.t3, d->regs.riscv.t4, d->regs.riscv.t5, d->regs.riscv.t6);
    off = dump_appendf(buf, cap, off, "sstatus=0x%lx sbadaddr=0x%lx scause=0x%lx\n",
            d->regs.riscv.sstatus, d->regs.riscv.sbadaddr, d->regs.riscv.scause);
#endif
    if(off <= 0)
        return;

    /*
     * The request (what dev_cntl_by_pid() would send) is put together here,
     * while no handler can run on this context. logd gets a bounded time to
     * take it and is not waited for: the id is anybody's to register once
     * the real logd is gone, and a crash report is not worth core's time.
     */
    proto_t in, req;
    PF->init(&in)->adds(&in, buf);
    PF->init(&req)->addi(&req, CTRL_WRITE)->add(&req, in.data, in.size);
    bool whole = (req.size > in.size); /* an item is left out when memory is short */
    PF->clear(&in);
    if(whole) {
        ipc_enable();
        ipc_call_bounded(logd_pid, FS_CMD_DEV_CNTL, &req, NULL, CORE_LOG_BUDGET_US);
        ipc_disable();
    }
    PF->clear(&req);
}

static void handle_event(kevent_t* kev) {
    switch(kev->type) {
    case KEV_PROC_EXIT:
        do_proc_exit(kev);
        return;
    case KEV_PROC_CREATED:
        do_proc_created(kev);
        return;
    case KEV_PROC_CORE_DUMP:
        do_proc_core_dump(kev);
        return;
    }
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    core_init();
    exit_pending_init();
    _ipc_servs = hashmap_new(16);

    if(ipc_serv_run(handle_ipc, NULL, NULL, IPC_NON_BLOCK) != 0) {
        klog("core: ipc setup refused!\n");
        return -1;
    }
    syscall0(SYS_CORE_READY);

    while(1) {
        kevent_t kev;
        if(syscall1(SYS_GET_KEVENT, (ewokos_addr_t)&kev) == 0) {
            ipc_disable();
            handle_event(&kev);
            /* vfsd answered just now: a good moment for the exits it owes */
            if(_exit_pending_num > 0 && !_vfs_slow)
                exit_pending_flush();
            ipc_enable();
        }
        else {
            if(_exit_pending_num > 0 && ipc_disable() == 0) {
                exit_pending_flush();
                ipc_enable();
            }
            usleep(50000);
        }
    }

    hashmap_free(_ipc_servs);
    free(_proc_info_table);
    return 0;
}
