#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ewoksys/syscall.h>
#include <ewoksys/vfs.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/proto.h>
#include <ewoksys/proc.h>
#include <ewoksys/fsinfo.h>

/* SYS_PLATFORM_CTL op 1 is the kernel's generic PSCI SYSTEM_RESET ABI
 * (same value on every machine); no machine header is consulted here. */
#define MACHINE_PLATFORM_RESET 1u

struct reboot_mount {
    int pid;
    uint32_t uuid;
    char path[FS_FULL_NAME_MAX];
};

/* collected on demand: the mount table has no fixed slot count */
static struct reboot_mount* _mounts = NULL;
static int _mounts_cap = 0;

static int should_unmount(const char* path) {
    if(path == NULL)
        return 0;
    if(strcmp(path, "/mnt") == 0 || strncmp(path, "/mnt/", 5) == 0)
        return 1;
    if(strcmp(path, "/boot") == 0 || strncmp(path, "/boot/", 6) == 0)
        return 1;
    if(strcmp(path, "/data") == 0 || strncmp(path, "/data/", 6) == 0)
        return 1;
    return 0;
}

static void collect_mounts(int* count) {
    *count = 0;
    for(int i = 0; ; i++) {
        mount_t mnt;
        int res = vfs_get_mount_by_id(i, &mnt);
        if(res == FS_MOUNT_ITER_END)
            break;
        if(res != 0)
            continue;
        if(mnt.pid <= 0 || !should_unmount(mnt.org_name))
            continue;

        int dup = 0;
        for(int j = 0; j < *count; j++) {
            if(_mounts[j].pid == mnt.pid &&
                    strcmp(_mounts[j].path, mnt.org_name) == 0) {
                dup = 1;
                break;
            }
        }
        if(dup)
            continue;

        if(*count >= _mounts_cap) {
            int ncap = _mounts_cap == 0 ? 8 : _mounts_cap * 2;
            struct reboot_mount* nm = (struct reboot_mount*)realloc(_mounts,
                    ncap * sizeof(struct reboot_mount));
            if(nm == NULL)
                return; /* OOM: unmount whatever was collected so far */
            _mounts = nm;
            _mounts_cap = ncap;
        }
        struct reboot_mount* m = &_mounts[*count];
        memset(m, 0, sizeof(*m));
        m->pid = mnt.pid;
        snprintf(m->path, sizeof(m->path), "%s", mnt.org_name);
        procinfo_t info;
        if(proc_info(mnt.pid, &info) == 0)
            m->uuid = info.uuid;
        (*count)++;
    }
}

static void wait_daemon_gone(const struct reboot_mount* m) {
    for(int tries = 0; tries < 2000; tries++) {
        procinfo_t info;
        if(proc_info(m->pid, &info) != 0 ||
                info.uuid != m->uuid ||
                info.state == UNUSED || info.state == ZOMBIE)
            return;
        usleep(10000);
    }
    printf("reboot: timeout waiting for %s (pid %d)\n", m->path, m->pid);
}

int main(int argc, char* argv[]) {
    (void)argc; (void)argv;

    /* Do not keep the shell's cwd busy on a filesystem we are unmounting. */
    chdir("/");

    int count = 0;
    collect_mounts(&count);

    for(int i = 0; i < count; i++) {
        proto_t out;
        PF->init(&out);
        int res = dev_cntl_by_pid(_mounts[i].pid, DEV_CMD_UMOUNT, NULL, &out);
        PF->clear(&out);
        printf("reboot: unmount %s (%s)\n", _mounts[i].path,
                res == 0 ? "ok" : "failed");
    }
    for(int i = 0; i < count; i++)
        wait_daemon_gone(&_mounts[i]);

    printf("reboot: reset\n");
    free(_mounts);
    ewokos_addr_t ret = syscall3(SYS_PLATFORM_CTL, MACHINE_PLATFORM_RESET, 0, 0);
    if(ret == (ewokos_addr_t)-1)
        printf("reboot: reset denied (missing CAP_ROOT; run via sudo)\n");
    else
        printf("reboot: reset returned %lld (platform did not reset)\n",
                (long long)ret);
    return 1;
}
