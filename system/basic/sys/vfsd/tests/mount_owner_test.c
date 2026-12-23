/* Compile the actual mount table with minimal, deterministic VFS primitives. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#define _VFSD_H_
#define FS_MOUNT_MAX 8
#define FS_FULL_NAME_MAX 128
#define DESC_MAX 32
typedef struct { int uid; } procinfo_t;
typedef struct { char name[32]; } fsinfo_t;
typedef struct node {
    struct node* father;
    int mount_id, refs, refs_w, pending_umount;
    fsinfo_t fsinfo;
} vfs_node_t;
typedef struct {
    int pid;
    uint32_t org_node;
    char org_name[FS_FULL_NAME_MAX], desc[DESC_MAX];
} mount_t;
static vfs_node_t nodes[6], *_vfs_root = nodes;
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
#include "../mount.c"

int main(void) {
    for (unsigned i = 0; i < 6; i++) nodes[i].mount_id = -1;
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
}
