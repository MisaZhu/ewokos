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
} usage_t;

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
     * spaces are counted only once, and the thread count excludes the leader. */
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

static JSValue snapshot(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv) {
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
    uint64_t sum = 0;
    for (uint32_t i = 0; i < sys.cores; ++i) {
        uint64_t busy = (uint64_t)sys.core_procs[i] + sys.core_kernels[i];
        if (busy > 1000000) busy = 1000000;
        sum += busy;
        if (JS_SetPropertyUint32(ctx,cores,i,JS_NewFloat64(ctx,busy/10000.0)) < 0) goto fail;
    }
    unsigned index = 0;
    for (int i = 0; i < count; ++i) {
        procinfo_t *p = &tasks[i];
        if (p->type == TASK_TYPE_THREAD || (uint32_t)p->pid >= limit) continue;
        p->cmd[sizeof p->cmd - 1] = 0;
        JSValue row = process_row(ctx,p,&usage[p->pid],state.kernel_usec);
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

void register_process(JSContext *ctx, JSValueConst global) {
    JS_SetPropertyStr(ctx,global,"nativeProcessSnapshot",
        JS_NewCFunction(ctx,snapshot,"nativeProcessSnapshot",0));
    JS_SetPropertyStr(ctx,global,"nativeDisplayScale",JS_NewFloat64(ctx,x_hidpi_ratio()));
}
