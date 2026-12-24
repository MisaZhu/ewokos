#include <ewoksys/activity.h>
#include <ewoksys/proc.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>
#include <ewoksys/usbmsc.h>
#include <signal.h>
#include <unistd.h>
#include <ewoksys/session.h>
#include <ewoksys/sys.h>
#include <ewoksys/syscall.h>
#include <procinfo.h>
#include <quickjs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <x/x.h>

/* Session lookup uses IPC. Resolve each common uid once, never once per row
 * per refresh. Keep only the public name, not the session record. */
static const char *user_name(int32_t uid, uint64_t now) {
    static struct {
        int32_t uid;
        uint64_t retry_at;
        char name[SESSION_USER_MAX + 1];
    } users[32];
    static unsigned count;
    static char number[16];
    if (uid < 0) return "kernel";
    unsigned i = 0;
    while (i < count && users[i].uid != uid) ++i;
    if (i < count && (!users[i].retry_at || now < users[i].retry_at))
        return users[i].name;
    if (i == sizeof users / sizeof users[0]) {
        snprintf(number, sizeof number, "%d", uid);
        return number;
    }
    if (i == count) ++count;
    users[i].uid = uid;
    session_info_t info = {0};
    if (session_get_by_uid(uid, &info) == 0 && info.user[0]) {
        snprintf(users[i].name, sizeof users[i].name, "%.*s", SESSION_USER_MAX, info.user);
        users[i].retry_at = 0;
    } else {
        snprintf(users[i].name, sizeof users[i].name, "%d", uid);
        users[i].retry_at = now + 5000000; /* retry after five seconds */
    }
    return users[i].name;
}

typedef struct {
    uint64_t usec;
    unsigned threads;
    uint32_t uuid;
    uint64_t in, out;
} usage_t;

JSValue nsh_battery(JSContext *);

static bool can_quit(const procinfo_t *p, int uid, int self) {
    /* Restrict destructive actions to user applications. The desktop and
     * session services must stay running, even when owned by this user. */
    return uid > 0 && p->uid == uid && p->pid > 1 && p->pid != self &&
        p->uuid && p->type == TASK_TYPE_PROC && p->state > CREATED && p->state < ZOMBIE &&
        !strncmp(p->cmd,"/apps/",6) && strncmp(p->cmd,"/apps/xapps/",12) &&
        strncmp(p->cmd,"/apps/activity/",15) && strncmp(p->cmd,"/apps/xfinder/",14) &&
        !strstr(p->cmd,"/apps/activity/res/App.tsx") &&
        !strstr(p->cmd," --activity") && !strstr(p->cmd," --p11 desktop") &&
        !strstr(p->cmd," --resident") && strncmp(p->cmd,"/apps/ewwayd/",13);
}

static JSValue activity_quit(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv) {
    int32_t pid;
    if (argc != 2 || !JS_IsNumber(argv[0]) || !JS_IsString(argv[1]) ||
        JS_ToInt32(ctx,&pid,argv[0]) < 0 || pid <= 1) return JS_FALSE;
    size_t len;
    const char *uuid = JS_ToCStringLen(ctx,&len,argv[1]);
    if (!uuid) return JS_EXCEPTION;
    procinfo_t p = {0};
    const int uid = getuid(), me = getpid();
    bool sent = false;
    if (!proc_info(pid,&p) && p.pid == pid && can_quit(&p,uid,me)) {
        char expected[16];
        snprintf(expected,sizeof expected,"%u",p.uuid);
        if (strlen(expected) == len && !memcmp(expected,uuid,len) &&
            proc_get_uuid(pid) == p.uuid)
            sent = kill(pid,SIGKILL) == 0;
    }
    JS_FreeCString(ctx,uuid);
    return JS_NewBool(ctx,sent);
}

static int set_io(JSContext *ctx, JSValue obj, const char *tab, uint64_t in, uint64_t out) {
    bool disk = !strcmp(tab,"disk");
    if (JS_SetPropertyStr(ctx,obj,disk ? "readBytes" : "rxBytes",JS_NewFloat64(ctx,in)) < 0 ||
        JS_SetPropertyStr(ctx,obj,disk ? "writeBytes" : "txBytes",JS_NewFloat64(ctx,out)) < 0)
        return -1;
    return 0;
}

/* Old drivers may not implement accounting. Absence of a total is distinct
 * from a successful sample with no traffic. A PID can be recycled between
 * the task snapshot and the IPC reply, so only merge identical UUIDs. */
static bool sample_io(int pid, usage_t *usage, uint32_t limit, usage_t *total) {
    proto_t out;
    PF->init(&out);
    bool available = false;
    if (!dev_cntl_by_pid(pid,ACTIVITY_CMD_IO,NULL,&out)) {
        int size = 0;
        const uint8_t *data = proto_read(&out,&size);
        activity_io_t io;
        if (data && size >= (int)sizeof io && !(size % sizeof io)) {
            memcpy(&io,data,sizeof io);
            if (io.pid == -1) {
                available = true;
                total->in += io.bytesIn;
                total->out += io.bytesOut;
                for (int i = 1; i < size / (int)sizeof io; ++i) {
                    memcpy(&io,data + i*sizeof io,sizeof io);
                    if ((uint32_t)io.pid >= limit || usage[io.pid].uuid != io.uuid) continue;
                    usage[io.pid].in += io.bytesIn;
                    usage[io.pid].out += io.bytesOut;
                }
            }
        }
    }
    PF->clear(&out);
    return available;
}

static int mount_stats(JSContext *ctx, JSValue row, int pid, bool usb) {
    proto_t out;
    PF->init(&out);
    usbfs_stats_t stats;
    bool valid = !dev_cntl_by_pid(pid,USBFS_CMD_STATS,NULL,&out) &&
        proto_read_to(&out,&stats,sizeof stats) == sizeof stats;
    PF->clear(&out);
    if (!valid) return 0;
    if (JS_SetPropertyStr(ctx,row,"readLocks",JS_NewUint32(ctx,stats.readers)) < 0 ||
        JS_SetPropertyStr(ctx,row,"writeLocks",JS_NewUint32(ctx,stats.writers)) < 0 ||
        (usb && (JS_SetPropertyStr(ctx,row,"ioBytes",JS_NewUint32(ctx,stats.io_bytes)) < 0 ||
                 JS_SetPropertyStr(ctx,row,"ioCalls",JS_NewUint32(ctx,stats.io_calls)) < 0)))
        return -1;
    return 0;
}

static JSValue activity_mounts(JSContext *ctx, const procinfo_t *tasks, int count) {
    JSValue mounts = JS_NewArray(ctx);
    if (JS_IsException(mounts)) return mounts;
    int n = 0;
#ifdef FS_MOUNT_ITER_END
    for (int i = 0; ; ++i) {
#else
    for (int i = 0; i < FS_MOUNT_MAX; ++i) {
#endif
        mount_t m;
        fsinfo_t root;
        int result = vfs_get_mount_by_id(i,&m);
#ifdef FS_MOUNT_ITER_END
        if (result == FS_MOUNT_ITER_END) break;
#endif
        if (result || vfs_get_by_name(m.org_name,&root) ||
            !FS_IS_TYPE(root.type,FS_TYPE_DIR)) continue;
        const char *cmd = "Unknown";
        for (int j = 0; j < count; ++j)
            if (tasks[j].pid == m.pid) { cmd = tasks[j].cmd; break; }
        const char *end = strchr(cmd,' ');
        JSValue row = JS_NewObject(ctx);
        if (JS_IsException(row)) goto fail;
        if (JS_SetPropertyStr(ctx,row,"path",JS_NewString(ctx,m.org_name)) < 0 ||
            JS_SetPropertyStr(ctx,row,"pid",JS_NewInt32(ctx,m.pid)) < 0 ||
            JS_SetPropertyStr(ctx,row,"driver",JS_NewStringLen(ctx,cmd,end ? (size_t)(end-cmd) : strlen(cmd))) < 0 ||
            (!strncmp(cmd,"/sbin/sdfsd",11) && mount_stats(ctx,row,m.pid,end && !strncmp(end," -u ",4)) < 0)) {
            JS_FreeValue(ctx,row);
            goto fail;
        }
        if (JS_SetPropertyUint32(ctx,mounts,n++,row) < 0) goto fail;
    }
    return mounts;
fail:
    JS_FreeValue(ctx,mounts);
    return JS_EXCEPTION;
}

static JSValue activity_interfaces(JSContext *ctx) {
    char *reply = dev_cmd("/dev/net0","ip");
    if (!reply) return JS_NewArray(ctx);
    JSValue array = JS_ParseJSON(ctx,reply,strlen(reply),"<net0>");
    free(reply);
    if (JS_IsArray(array)) return array;
    if (JS_IsException(array)) JS_FreeValue(ctx,JS_GetException(ctx));
    else JS_FreeValue(ctx,array);
    return JS_NewArray(ctx);
}

static int activity_data(JSContext *ctx, JSValue result, const char *tab, procinfo_t *tasks,
                         int count, usage_t *usage, uint32_t limit) {
    if (!strcmp(tab,"energy")) {
        JSValue battery = nsh_battery(ctx);
        return JS_IsException(battery) ? -1 : JS_SetPropertyStr(ctx,result,"battery",battery);
    }
    bool disk = !strcmp(tab,"disk");
    if (!disk && strcmp(tab,"network")) return 0;
    const char *driver = disk ? "/sbin/sdfsd" : "/drivers/netd";
    size_t len = strlen(driver);
    usage_t total = {0};
    bool available = false;
    for (int i = 0; i < count; ++i) {
        procinfo_t *p = &tasks[i];
        p->cmd[sizeof p->cmd - 1] = 0;
        if ((uint32_t)p->pid < limit) usage[p->pid].uuid = p->uuid;
    }
    for (int i = 0; i < count; ++i) {
        const procinfo_t *p = &tasks[i];
        if (p->type == TASK_TYPE_PROC && !strncmp(p->cmd,driver,len) &&
            (!p->cmd[len] || p->cmd[len] == ' ') && sample_io(p->pid,usage,limit,&total))
            available = true;
    }
    if (available && set_io(ctx,result,tab,total.in,total.out) < 0) return -1;
    if (!available)
        for (uint32_t i = 0; i < limit; ++i) usage[i].uuid = 0;
    JSValue array = disk ? activity_mounts(ctx,tasks,count) : activity_interfaces(ctx);
    return JS_IsException(array) ? -1 : JS_SetPropertyStr(ctx,result,disk ? "mounts" : "interfaces",array);
}

static JSValue process_row(JSContext *ctx, const procinfo_t *p, const usage_t *usage, uint64_t now) {
    static const char *const states[] = {
        "Unused", "Created", "Sleeping", "Waiting", "Blocked", "Ready", "Running", "Zombie"
    };
    const char *state = (unsigned)p->state < sizeof states / sizeof states[0]
        ? states[p->state] : "Unknown";
    const char *name = p->cmd, *end = name;
    while (*end && *end != ' ' && *end != '\t') {
        if (*end == '/') name = end + 1;
        ++end;
    }
    char uuid[16];
    snprintf(uuid, sizeof uuid, "%u", p->uuid);
    JSValue row = JS_NewObject(ctx);
    if (JS_IsException(row)) return row;
    /* CPU uses one core as 100%, matching classic xprocs. Shared address
     * spaces are counted once. Only Activity Monitor includes the leader. */
    if (JS_SetPropertyStr(ctx,row,"uuid",JS_NewString(ctx,uuid)) < 0 ||
        JS_SetPropertyStr(ctx,row,"pid",JS_NewInt32(ctx,p->pid)) < 0 ||
        JS_SetPropertyStr(ctx,row,"ppid",JS_NewInt32(ctx,p->father_pid)) < 0 ||
        JS_SetPropertyStr(ctx,row,"uid",JS_NewInt32(ctx,p->uid)) < 0 ||
        JS_SetPropertyStr(ctx,row,"user",JS_NewString(ctx,user_name(p->uid,now))) < 0 ||
        JS_SetPropertyStr(ctx,row,"name",JS_NewStringLen(ctx,name,end-name)) < 0 ||
        JS_SetPropertyStr(ctx,row,"cmd",JS_NewString(ctx,p->cmd)) < 0 ||
        JS_SetPropertyStr(ctx,row,"state",JS_NewString(ctx,state)) < 0 ||
        JS_SetPropertyStr(ctx,row,"core",JS_NewUint32(ctx,p->core)) < 0 ||
        JS_SetPropertyStr(ctx,row,"cpu",JS_NewFloat64(ctx,(usage->usec+p->run_usec)/10000.0)) < 0 ||
        JS_SetPropertyStr(ctx,row,"memory",JS_NewFloat64(ctx,p->heap_size)) < 0 ||
        JS_SetPropertyStr(ctx,row,"threads",JS_NewUint32(ctx,usage->threads)) < 0) {
        JS_FreeValue(ctx,row);
        return JS_EXCEPTION;
    }
    return row;
}

static JSValue collect(JSContext *ctx, const char *tab) {
    sys_info_t sys;
    sys_state_t state = {0};
    if (sys_get_sys_info(&sys) < 0 || !sys.cores || sys.cores > MAX_CORE_NUM ||
        !sys.max_task_num || sys.max_task_num > INT32_MAX ||
        (int)syscall1(SYS_GET_SYS_STATE,(ewokos_addr_t)&state) < 0)
        return JS_ThrowInternalError(ctx,"System snapshot unavailable");

    /* One bounded task-table read avoids polling every PID or racing a
     * separately sampled process count. PIDs index the kernel task table. */
    const uint32_t limit = sys.max_task_num;
    procinfo_t *tasks = calloc(limit,sizeof *tasks);
    usage_t *usage = calloc(limit,sizeof *usage);
    if (!tasks || !usage) {
        free(tasks);
        free(usage);
        return JS_ThrowOutOfMemory(ctx);
    }
    int count = syscall2(SYS_GET_PROCS,limit,(ewokos_addr_t)tasks);
    if (count < 0 || (uint32_t)count > limit) {
        free(tasks);
        free(usage);
        return JS_ThrowInternalError(ctx,"Process snapshot unavailable");
    }
    for (int i = 0; i < count; ++i) {
        const procinfo_t *p = &tasks[i];
        if (p->type == TASK_TYPE_THREAD && (uint32_t)p->father_pid < limit) {
            usage[p->father_pid].threads++;
            usage[p->father_pid].usec += p->run_usec;
        }
    }
    JSValue result = JS_NewObject(ctx), cores = JS_NewArray(ctx), rows = JS_NewArray(ctx);
    if (JS_IsException(result) || JS_IsException(cores) || JS_IsException(rows)) goto fail;
    uint64_t sum = 0, kernel = 0;
    for (uint32_t i = 0; i < sys.cores; ++i) {
        uint64_t busy = (uint64_t)sys.core_procs[i] + sys.core_kernels[i];
        if (busy > 1000000) busy = 1000000;
        sum += busy;
        kernel += sys.core_kernels[i] < busy ? sys.core_kernels[i] : busy;
        if (JS_SetPropertyUint32(ctx,cores,i,JS_NewFloat64(ctx,busy/10000.0)) < 0) goto fail;
    }
    const int uid = getuid(), pid = getpid();
    if (tab && activity_data(ctx,result,tab,tasks,count,usage,limit) < 0) goto fail;
    unsigned index = 0;
    for (int i = 0; i < count; ++i) {
        procinfo_t *p = &tasks[i];
        if (p->type == TASK_TYPE_THREAD || (uint32_t)p->pid >= limit) continue;
        p->cmd[sizeof p->cmd - 1] = 0;
        usage_t *u = &usage[p->pid];
        if (tab) ++u->threads;
        JSValue row = process_row(ctx,p,u,state.kernel_usec);
        if (!JS_IsException(row) && tab &&
            (JS_SetPropertyStr(ctx,row,"canQuit",JS_NewBool(ctx,can_quit(p,uid,pid))) < 0 ||
             JS_SetPropertyStr(ctx,row,"priority",JS_NewUint32(ctx,p->priority)) < 0 ||
             JS_SetPropertyStr(ctx,row,"start",JS_NewUint32(ctx,p->start_sec)) < 0 ||
             JS_SetPropertyStr(ctx,row,"shm",JS_NewFloat64(ctx,p->shm_size)) < 0 ||
             (u->uuid == p->uuid && u->uuid && set_io(ctx,row,tab,u->in,u->out) < 0))) {
            JS_FreeValue(ctx,row);
            goto fail;
        }
        if (JS_IsException(row) || JS_SetPropertyUint32(ctx,rows,index++,row) < 0) goto fail;
    }
    /* Managed RAM excludes firmware holes. Match the classic monitor's
     * accounting of page, split-page and kernel allocator free blocks. */
    uint64_t heap = sys.allocable_phy_mem_top - sys.allocable_phy_mem_base;
    if (state.allocable_ram && state.allocable_ram < heap) heap = state.allocable_ram;
    uint64_t total = heap + (state.kernel_ram ? state.kernel_ram : sys.allocable_phy_mem_base - sys.phy_offset);
    uint64_t avail = (uint64_t)state.mem.free + state.free_1k + state.mem.kfree;
    if (JS_SetPropertyStr(ctx,result,"cpu",JS_NewFloat64(ctx,sum/(10000.0*sys.cores))) < 0 ||
        JS_SetPropertyStr(ctx,result,"memTotal",JS_NewFloat64(ctx,total)) < 0 ||
        JS_SetPropertyStr(ctx,result,"memUsed",JS_NewFloat64(ctx,avail < total ? total-avail : 0)) < 0 ||
        JS_SetPropertyStr(ctx,result,"cores",JS_DupValue(ctx,cores)) < 0 ||
        JS_SetPropertyStr(ctx,result,"processes",JS_DupValue(ctx,rows)) < 0) goto fail;
    if (tab && (
        JS_SetPropertyStr(ctx,result,"uid",JS_NewInt32(ctx,uid)) < 0 ||
        JS_SetPropertyStr(ctx,result,"self",JS_NewInt32(ctx,pid)) < 0 ||
        JS_SetPropertyStr(ctx,result,"system",JS_NewFloat64(ctx,kernel/(10000.0*sys.cores))) < 0 ||
        JS_SetPropertyStr(ctx,result,"user",JS_NewFloat64(ctx,(sum-kernel)/(10000.0*sys.cores))) < 0 ||
        JS_SetPropertyStr(ctx,result,"arch",JS_NewString(ctx,sys.arch)) < 0 ||
        JS_SetPropertyStr(ctx,result,"uptime",JS_NewFloat64(ctx,state.kernel_usec/1000000.0)) < 0 ||
        JS_SetPropertyStr(ctx,result,"kernelMemory",JS_NewFloat64(ctx,total-heap)) < 0 ||
        JS_SetPropertyStr(ctx,result,"sharedMemory",JS_NewFloat64(ctx,state.mem.shared)) < 0)) goto fail;
    goto done;
fail:
    JS_FreeValue(ctx,result);
    result = JS_EXCEPTION;
done:
    JS_FreeValue(ctx,cores);
    JS_FreeValue(ctx,rows);
    free(tasks);
    free(usage);
    return result;
}

static JSValue snapshot(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv) {
    return collect(ctx,NULL);
}

static JSValue activity_snapshot(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv) {
    if (argc && !JS_IsString(argv[0])) return JS_ThrowTypeError(ctx,"Expected tab name");
    const char *tab = argc ? JS_ToCString(ctx,argv[0]) : NULL;
    if (argc && !tab) return JS_EXCEPTION;
    JSValue value = collect(ctx,tab ? tab : "cpu");
    if (tab) JS_FreeCString(ctx,tab);
    return value;
}

void register_activity(JSContext *ctx, JSValueConst global) {
    JS_SetPropertyStr(ctx,global,"nativeProcessSnapshot",
        JS_NewCFunction(ctx,activity_snapshot,"nativeProcessSnapshot",1));
    JS_SetPropertyStr(ctx,global,"nativeActivityQuit",
        JS_NewCFunction(ctx,activity_quit,"nativeActivityQuit",2));
    JS_SetPropertyStr(ctx,global,"nativeDisplayScale",JS_NewFloat64(ctx,x_hidpi_ratio()));
}

void register_process(JSContext *ctx, JSValueConst global) {
    JS_SetPropertyStr(ctx,global,"nativeProcessSnapshot",
        JS_NewCFunction(ctx,snapshot,"nativeProcessSnapshot",0));
    JS_SetPropertyStr(ctx,global,"nativeDisplayScale",JS_NewFloat64(ctx,x_hidpi_ratio()));
}
