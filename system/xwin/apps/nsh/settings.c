#include <ctype.h>
#include <ewoksys/proc.h>
#include <ewoksys/sys.h>
#include <ewoksys/syscall.h>
#include <ewoksys/vdevice.h>
#include <fcntl.h>
#include <quickjs.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <x/x.h>

static JSValue general(JSContext *ctx) {
    sys_info_t sys = {0};
    sys_state_t state = {0};
    if (sys_get_sys_info(&sys) < 0 ||
        (int)syscall1(SYS_GET_SYS_STATE, (ewokos_addr_t)&state) < 0)
        return JS_NULL;
    JSValue info = JS_NewObject(ctx);
    if (JS_IsException(info)) return info;
    if (JS_SetPropertyStr(ctx, info, "machine", JS_NewString(ctx, sys.machine)) < 0 ||
        JS_SetPropertyStr(ctx, info, "arch", JS_NewString(ctx, sys.arch)) < 0 ||
        JS_SetPropertyStr(ctx, info, "cores", JS_NewUint32(ctx, sys.cores)) < 0 ||
        JS_SetPropertyStr(ctx, info, "memory", JS_NewFloat64(ctx,
            sys.total_usable_mem_size ? sys.total_usable_mem_size : sys.total_phy_mem_size)) < 0 ||
        JS_SetPropertyStr(ctx, info, "uptime", JS_NewFloat64(ctx, state.kernel_usec / 1000000.0)) < 0) {
        JS_FreeValue(ctx, info);
        return JS_EXCEPTION;
    }
    return info;
}

JSValue nsh_battery(JSContext *ctx) {
    sys_info_t sys = {0};
    /* As in statusbar, ignore the QEMU power driver's synthetic test ramp. */
    if (sys_get_sys_info(&sys) < 0 || !strcmp(sys.machine, "virt")) return JS_NULL;
    int fd = open("/dev/power0", O_RDONLY);
    if (fd < 0) return JS_NULL;
    uint8_t data[3];
    int n = read(fd, data, sizeof data);
    close(fd);
    if (n != 3 || !data[0] || data[2] > 100) return JS_NULL;
    JSValue info = JS_NewObject(ctx);
    if (JS_IsException(info)) return info;
    if (JS_SetPropertyStr(ctx, info, "charging", JS_NewBool(ctx, !!data[1])) < 0 ||
        JS_SetPropertyStr(ctx, info, "percent", JS_NewUint32(ctx, data[2])) < 0) {
        JS_FreeValue(ctx, info);
        return JS_EXCEPTION;
    }
    return info;
}

static JSValue launch_app(JSContext *ctx, const char *path) {
    struct stat st;
    if (stat(path, &st) < 0) return JS_FALSE;
    if (x_set_top_app(path) == 0) return JS_TRUE;
    int pid = fork();
    if (!pid) {
        proc_detach();
        setenv("X_APP_NAME", path);
        proc_exec(path);
        _exit(127);
    }
    return JS_NewBool(ctx, pid > 0);
}

static int bt_command(const char *cmd) {
    if (!strcmp(cmd, "state") || !strcmp(cmd, "devices") || !strcmp(cmd, "open") ||
        !strcmp(cmd, "close") || !strcmp(cmd, "scan") || !strcmp(cmd, "stop"))
        return 1;
    if (strncmp(cmd, "pair ", 5) && strncmp(cmd, "unpair ", 7) &&
        strncmp(cmd, "connect ", 8) && strncmp(cmd, "disconnect ", 11))
        return 0;
    const char *addr = strchr(cmd, ' ') + 1;
    if (strlen(addr) != 17) return 0;
    for (int i = 0; i < 17; ++i)
        if (i % 3 == 2 ? addr[i] != ':' : !isxdigit((unsigned char)addr[i]))
            return 0;
    return 1;
}

/* Only the installed Settings entry gets this API. Device paths and verbs
 * are fixed. Credentials stay with xwifi, the existing connection editor. */
static JSValue request(JSContext *ctx, const char *device, const char *cmd) {
    if (!strcmp(device, "general") && !*cmd) return general(ctx);
    if (!strcmp(device, "battery") && !*cmd) return nsh_battery(ctx);
    if (!strcmp(device, "general") && !strcmp(cmd, "monitor"))
        return launch_app(ctx, "/apps/xprocs/xprocs");
    if (!strcmp(device, "wifi") && !strcmp(cmd, "manage"))
        return launch_app(ctx, "/apps/xwifi/xwifi");

    const char *path;
    if (!strcmp(device, "network") && !strcmp(cmd, "ip"))
        path = "/dev/net0";
    else if (!strcmp(device, "wifi") &&
             (!strcmp(cmd, "state") || !strcmp(cmd, "list") || !strcmp(cmd, "scan")))
        path = "/dev/wl0";
    else if (!strcmp(device, "bluetooth") && bt_command(cmd))
        path = "/dev/bt0";
    else
        return JS_NULL;

    char *reply = dev_cmd(path, cmd);
    if (!reply) return JS_NULL;
    JSValue value = JS_NewString(ctx, reply);
    free(reply);
    return value;
}

static JSValue settings(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv) {
    if (argc < 1 || argc > 2 || !JS_IsString(argv[0]) ||
        (argc == 2 && !JS_IsString(argv[1]))) return JS_NULL;
    size_t n, m = 0;
    const char *device = JS_ToCStringLen(ctx, &n, argv[0]);
    if (!device) return JS_EXCEPTION;
    const char *cmd = argc == 2 ? JS_ToCStringLen(ctx, &m, argv[1]) : "";
    JSValue result = JS_EXCEPTION;
    if (cmd) {
        result = n == strlen(device) && m == strlen(cmd) ? request(ctx, device, cmd) : JS_NULL;
        if (argc == 2) JS_FreeCString(ctx, cmd);
    }
    JS_FreeCString(ctx, device);
    return result;
}

void register_settings(JSContext *ctx, JSValueConst global) {
    JS_SetPropertyStr(ctx, global, "nativeDisplayScale", JS_NewFloat64(ctx, x_hidpi_ratio()));
    JS_SetPropertyStr(ctx, global, "nativeSettings",
                      JS_NewCFunction(ctx, settings, "nativeSettings", 2));
}
