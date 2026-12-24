/* Compile the actual mount table with minimal, deterministic VFS primitives. */
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#define _VFSD_H_
#include <ewoksys/fsinfo.h>
typedef struct { int uid; } procinfo_t;
typedef struct node {
    struct node* father;
    int mount_id, refs, refs_w, pending_umount;
    fsinfo_t fsinfo;
} vfs_node_t;
/* Each mount needs a covered node and a device root. Include one extra
 * pair to test the full-table failure and later reuse. */
enum { TEST_MOUNTS = 128 };
static vfs_node_t nodes[1 + 2 * (TEST_MOUNTS + 1)], *_vfs_root = nodes;
static int task_owner[100];
enum { SYS_GET_PID = 1 };
static int syscall1(int call, int task) {
    assert(call == SYS_GET_PID && task >= 0 && task < 100);
    return task_owner[task];
}
static int proc_info(int pid, procinfo_t* p) { p->uid = pid == 1 ? 0 : 1; return 0; }
static int vfsd_check_owner(int pid, fsinfo_t* i) { (void)i; return pid == 1 ? 0 : -1; }
static int vfsd_check_access(int pid, fsinfo_t* i, int mode) {
    (void)pid; (void)i; assert(mode == W_OK); return -1;
}
static void vfsd_fullname(vfs_node_t* n, char* s, int size) {
    snprintf(s, size, "/dev/%s", n->fsinfo.name);
}
static uint32_t vfs_get_node_id(vfs_node_t* n) { return n - nodes + 1; }
static vfs_node_t* vfs_get_node_by_id(uint32_t id) { return &nodes[id - 1]; }
static void vfs_remove(int pid, vfs_node_t* n) { (void)pid; n->father = NULL; }
static void vfs_add_node(int pid, vfs_node_t* f, vfs_node_t* n) { (void)pid; n->father = f; }
static void vfsd_del_node(vfs_node_t* n) { assert(!n->father); }
static int fail_growth;
static void *test_realloc(void *p, size_t size) {
    if (fail_growth) return NULL;
    return realloc(p, size);
}
#define realloc test_realloc
#include "../mount.c"
#undef realloc

static void test_capacity(void) {
    mount_t record;

    memset(nodes, 0, sizeof(nodes));
    for (unsigned i = 0; i < sizeof(nodes)/sizeof(nodes[0]); ++i)
        nodes[i].mount_id = -1;
    task_owner[20] = 20;
    for (int i = 0; i < TEST_MOUNTS; ++i) {
        vfs_node_t *org = &nodes[1 + 2*i], *dev = org + 1;
        org->father = _vfs_root;
        snprintf(org->fsinfo.name, sizeof(org->fsinfo.name), "console%d", i);
        assert(vfsd_mount(10, org, dev, "console") == 0 && dev->mount_id == i);
    }

    vfs_node_t *extra = &nodes[1 + 2*TEST_MOUNTS], *replacement = extra + 1;
    extra->father = _vfs_root;
    strcpy(extra->fsinfo.name, "xconsole255");
    fail_growth = 1;
    assert(vfsd_mount(20, extra, replacement, "xconsole") == -1);
    assert(extra->father == _vfs_root && !replacement->father && replacement->mount_id == -1);
    assert(vfsd_get_mount_by_id(-1, &record) == -1);
    assert(vfsd_get_mount_by_id(TEST_MOUNTS, &record) == FS_MOUNT_ITER_END);
    for (int i = 0; i < TEST_MOUNTS; ++i) {
        assert(vfsd_get_mount_by_id(i, &record) == 0);
        assert(record.pid == 10 && record.org_node == vfs_get_node_id(&nodes[1 + 2*i]));
    }

    /* A busy high slot stays reserved until its last reference closes. */
    vfs_node_t *last = extra - 1;
    last->refs = 1;
    vfsd_umount(10, last);
    assert(last->pending_umount && get_mount_pid(last) == 10);
    assert(vfsd_mount(20, extra, replacement, "xconsole") == -1);
    fail_growth = 0;
    last->refs = 0;
    vfs_try_finish_umount(last);
    assert(get_mount_pid(last) == -1 && vfsd_get_mount_by_id(TEST_MOUNTS-1, &record) == -1);
    assert(vfsd_mount(20, extra, replacement, "xconsole") == 0);
    assert(replacement->mount_id == TEST_MOUNTS-1 && get_mount_pid(last) == -1);
    vfs_umount_by_pid(10);
    assert(vfsd_get_mount_by_id(TEST_MOUNTS-1, &record) == 0);
    assert(record.pid == 20 && !strcmp(record.org_name, "/dev/xconsole255"));
    vfs_umount_by_pid(20);
    for (int i = 0; i < TEST_MOUNTS; ++i)
        assert(vfsd_get_mount_by_id(i, &record) == -1);
    printf("VFS %d mounts, exhaustion, deferred release and slot reuse passed\n", TEST_MOUNTS);
}

int main(void) {
    for (unsigned i = 0; i < sizeof(nodes)/sizeof(nodes[0]); i++) nodes[i].mount_id = -1;
    task_owner[1] = 1;
    task_owner[10] = task_owner[50] = task_owner[51] = 10;
    nodes[1].father = nodes[3].father = nodes[5].father = _vfs_root;
    strcpy(nodes[1].fsinfo.name, "usb0");
    strcpy(nodes[3].fsinfo.name, "usb0");
    assert(vfsd_check_mount_access(50, &nodes[3]) == -1);
    assert(vfsd_mount(10, &nodes[1], &nodes[2], "usb-hid") == 0);
    assert(vfsd_mount(50, &nodes[3], &nodes[4], "usb-hid") == 0);
    assert(get_mount_pid(&nodes[2]) == 10 && get_mount_pid(&nodes[4]) == 10);
    task_owner[50] = -1; /* pool shrink */
    vfs_umount_by_pid(50);
    assert(get_mount_pid(&nodes[4]) == 10);
    task_owner[50] = 50; /* unrelated task reuses the slot */
    assert(check_mount(50, &nodes[4]) < 0);
    assert(check_mount(51, &nodes[4]) == 0);
    assert(check_mount(1, &nodes[4]) == 0);
    vfsd_umount(50, &nodes[4]);
    assert(get_mount_pid(&nodes[4]) == 10);
    vfs_umount_by_pid(10);
    assert(get_mount_pid(&nodes[2]) == -1 && get_mount_pid(&nodes[4]) == -1);
    task_owner[52] = -1;
    assert(vfsd_mount(52, &nodes[5], &nodes[4], "dead") == -1);
    puts("VFS mount process ownership and remount worker recycling passed");
    test_capacity();
}
