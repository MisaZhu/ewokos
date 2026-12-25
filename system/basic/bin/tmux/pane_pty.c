#include "pane_pty.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <ewoksys/fsinfo.h>
#include <ewoksys/klog.h>
#include <ewoksys/proc.h>
#include <ewoksys/proto.h>
#include <ewoksys/tty.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>

/* Same authenticated tty protocol as Foot. Each driver has private queues
 * after fork, independent of the server and every other pane. */
#include "../../../xwin/apps/nsh/daily-pty-slave.inc"

#define PANE_SHELL "/bin/shell"
typedef struct {
    int driver, slave, child;
    unsigned uuid;
} pane_t;
static pane_t panes[PANE_SLOTS];

static pane_t *lookup(int slot) {
    return slot >= 0 && slot < PANE_SLOTS ? &panes[slot] : NULL;
}

static int live(pane_t *p) {
    return p && p->driver > 0 && p->uuid && proc_check_uuid(p->driver, p->uuid);
}

/* A null reply suppresses the device's return code in dev_cntl_by_pid. */
static int command(pane_t *p, int cmd, proto_t *in) {
    if (!live(p)) return -1;
    proto_t reply;
    PF->init(&reply);
    int rc = dev_cntl_by_pid(p->driver, cmd, in, &reply);
    PF->clear(&reply);
    return rc;
}

static int reaped(int pid) {
    if (pid <= 0) return 1;
    int rc = waitpid(pid, NULL, WNOHANG);
    return rc == pid || (rc < 0 && errno != EINTR);
}

static int await_exit(int pid, int retries) {
    while (!reaped(pid)) {
        if (!retries--) return 0;
        usleep(10000);
    }
    return 1;
}

void pane_close(int slot) {
    pane_t *p = lookup(slot);
    if (!p || p->driver <= 0) return;
    if (p->slave >= 0) {
        command(p, MASTER_END, NULL);
        close(p->slave);
    }
    if (!await_exit(p->child, 15)) {
        /* A shell blocked on a foreground job may not observe the EOF.
         * Check its post-exec identity before signalling it. */
        procinfo_t info;
        if (!proc_info(p->child, &info) && info.father_pid == getpid() &&
            info.uid == (int)getuid() && info.uuid && !strcmp(info.cmd, PANE_SHELL) &&
            proc_check_uuid(p->child, info.uuid)) {
            kill(p->child, SIGKILL);
            await_exit(p->child, 10);
        }
    }
    if (!reaped(p->driver)) {
        command(p, DEV_CMD_UMOUNT, NULL);
        if (!await_exit(p->driver, 20) && live(p)) {
            kill(p->driver, SIGKILL);
            await_exit(p->driver, 10);
        }
    }
    *p = (pane_t){0};
    klog("TMUX_PANE close slot=%d\n", slot);
}

int pane_resize(int slot, int rows, int cols) {
    pane_t *p = lookup(slot);
    if (!live(p) || p->slave < 0 || rows < 1 || cols < 1 || rows > 4096 || cols > 4096)
        return -1;
    struct winsize ws = {.ws_row = rows, .ws_col = cols}, actual = {0};
    if (ioctl(p->slave, TIOCSWINSZ, &ws) || ioctl(p->slave, TIOCGWINSZ, &actual))
        return -1;
    return actual.ws_row == rows && actual.ws_col == cols ? 0 : -1;
}

/* Don't leave an orphaned driver behind if the server is killed. */
static int check_master(vdevice_t *dev, void *arg) {
    if (!proc_check_uuid(master, master_uuid)) {
        hangup = 1;
        vdevice_wakeup(dev, VFS_EVT_CLOSE | VFS_EVT_RD | VFS_EVT_WR);
        device_stop(dev);
    } else {
        usleep(100000);
    }
    return 0;
}

static void run_shell(int slot, const char *node, int slave) {
    if (dup2(slave, 0) < 0 || dup2(slave, 1) < 0 || dup2(slave, 2) < 0 ||
        dup2(slave, VFS_BACKUP_FD0) < 0 || dup2(slave, VFS_BACKUP_FD1) < 0)
        _exit(1);
    for (int i = 3; i < MAX_OPEN_FILE_PER_PROC; i++)
        if (i != VFS_BACKUP_FD0 && i != VFS_BACKUP_FD1) close(i);
    char id[16];
    snprintf(id, sizeof(id), "%%%d", slot);
    unsetenv("EW_START_TOKEN");
    unsetenv("EW_APP_ID");
    setenv("TERM", "screen-256color");
    setenv("COLORTERM", "truecolor");
    setenv("TMUX_PANE", id);
    setenv("CONSOLE_ID", node);
    setenv("EW_PTY_DISCARD_PARTIAL", "1");
    proc_exec(PANE_SHELL);
    _exit(1);
}

int pane_open(int slot, int rows, int cols) {
    pane_t *p = lookup(slot);
    if (!p || p->driver > 0 || rows < 1 || cols < 1 || rows > 4096 || cols > 4096)
        return -1;
    master = getpid();
    master_uuid = proc_get_uuid(master);
    if (!master_uuid) return -1;
    char node[64];
    snprintf(node, sizeof(node), "/tmp/.tmuxpty%d-%d", master, slot);
    p->slave = -1;
    p->driver = fork();
    if (!p->driver) {
        for (int i = 3; i < MAX_OPEN_FILE_PER_PROC; i++) close(i);
        tty_init(&tty);
        vdevice_t dev = {.read = slave_read, .write = slave_write, .dev_cntl = slave_cmd,
                         .check_poll_events = slave_poll, .loop_step = check_master};
        strcpy(dev.desc, "tmuxpty");
        _exit(device_run(&dev, node, FS_TYPE_CHAR, 0600, false));
    }
    if (p->driver < 0) goto fail;
    p->uuid = proc_get_uuid(p->driver);
    for (int i = 0; i < 100; i++) {
        if (reaped(p->driver)) { p->driver = 0; goto fail; }
        if (dev_get_pid(node) == p->driver && (p->slave = open(node, O_RDWR)) >= 0)
            break;
        usleep(10000);
    }
    if (pane_resize(slot, rows, cols)) goto fail;
    p->child = fork();
    if (!p->child) run_shell(slot, node, p->slave);
    if (p->child < 0) goto fail;
    klog("TMUX_PANE open slot=%d rows=%d cols=%d shell=%d\n", slot, rows, cols, p->child);
    return 0;
fail:
    klog("TMUX_PANE failed slot=%d\n", slot);
    pane_close(slot);
    return -1;
}

int pane_write(int slot, const char *bytes, int len) {
    pane_t *p = lookup(slot);
    if (!p || !bytes || len < 1 || len > PTY_INPUT) return -1;
    proto_t in;
    PF->init(&in)->add(&in, bytes, len);
    int rc = in.size ? command(p, MASTER_WRITE, &in) : -1;
    PF->clear(&in);
    return rc;
}

int pane_read(int slot, char *buf, int cap) {
    pane_t *p = lookup(slot);
    if (!live(p) || !buf || cap < PTY_OUTPUT) return -1;
    proto_t in, out;
    PF->init(&in);
    PF->init(&out);
    int rc = dev_cntl_by_pid(p->driver, MASTER_IO, &in, &out);
    int n = 0;
    const char *data = proto_read(&out, &n);
    if (rc || n < 0 || n > PTY_OUTPUT || (n && !data)) n = -1;
    else if (n) memcpy(buf, data, n);
    else if (reaped(p->child)) {
        p->child = 0;
        n = -1;
    }
    PF->clear(&in);
    PF->clear(&out);
    return n;
}
