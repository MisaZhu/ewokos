#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { FS_TYPE_CHAR = 5, DEV_CMD_REMOUNT = 9 };
#define FS_IS_TYPE(x,y) ((x) == (y))
typedef struct { int type, mount_pid; } fsinfo_t;
typedef struct { const char* path; } proto_t;
typedef struct {
    void (*adds)(proto_t*, const char*);
} builder_t;
static void adds(proto_t* p, const char* path) { p->path = path; }
static builder_t* init(proto_t* p) {
    static builder_t b = {adds};
    p->path = NULL;
    return &b;
}
static struct {
    builder_t* (*init)(proto_t*);
    builder_t* (*clear)(proto_t*);
} pf = {init, init}, *PF = &pf;
static int visible, remounts, fail;
static uint32_t uuid = 123;
static fsinfo_t node = {FS_TYPE_CHAR, 46};
static int vfs_get_by_name(const char* path, fsinfo_t* out) {
    assert(!strcmp(path, "/dev/usb0"));
    if (!visible) return -1;
    *out = node;
    return 0;
}
static uint32_t proc_get_uuid(int pid) { return pid == 46 ? uuid : 0; }
static int proc_check_uuid(int pid, uint32_t expected) {
    return expected && expected == proc_get_uuid(pid);
}
static int dev_cntl_by_pid(int pid, int cmd, proto_t* in, proto_t* out) {
    assert(pid == 46 && cmd == DEV_CMD_REMOUNT && !strcmp(in->path, "/dev/usb0"));
    assert(out != NULL);
    remounts++;
    if (fail == 1) return -1;
    if (fail != 2) visible = 1;
    return 0;
}
#include "../usb_root_mount.h"

int main(void) {
    assert(usb_root_owner().pid < 0);
    visible = 1;
    usb_root_owner_t owner = usb_root_owner();
    assert(owner.pid == 46 && owner.uuid == 123);
    assert(!usb_root_verify(owner) && !remounts);
    node.type = 2;
    assert(usb_root_owner().pid == 0);
    assert(usb_root_verify(owner) < 0 && !remounts);
    node.type = FS_TYPE_CHAR;
    node.mount_pid = 99;
    assert(usb_root_verify(owner) < 0 && !remounts);
    node.mount_pid = 46;
    visible = 0;
    uuid++;
    assert(usb_root_verify(owner) < 0 && !remounts);
    uuid--;
    assert(!usb_root_verify(owner) && remounts == 1);
    assert(!usb_root_verify(owner) && remounts == 1);
    visible = 0;
    fail = 1;
    assert(usb_root_verify(owner) < 0 && remounts == 2);
    fail = 2;
    assert(usb_root_verify(owner) < 0 && remounts == 3);
    puts("USB root identity, missing path recovery and conflict checks passed");
}
