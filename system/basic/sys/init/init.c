#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <fcntl.h>
#include <ewoksys/syscall.h>
#include <ewoksys/vfs.h>
#include <ewoksys/vdevice.h>

#include <ewoksys/klog.h>
#include <ewoksys/ipc.h>
#include <ewoksys/ipc_serv.h>
#include <ewoksys/session.h>
#include <ewoksys/proc.h>
#include <ewoksys/wait.h>
#include <dirent.h>
#include <sys/shm.h>
#include <ewoksys/usbmsc.h>

#include "cap_policy.h"
#include <bsp/bsp_init.h>

/* Per-machine driver namespace, PCIe-owner path and rescue-console serial
 * daemon, answered at runtime by this machine's libbsp (bsp_init contract)
 * -- no platform macros. */
static char _pcied_path[64];
static size_t _pcied_len;

extern void* read_fs(const char* fname, off_t* size);

/*
 * Load a program from the rootfs.  This runs in the forked child, which has
 * its own address space: SYS_MEM_MAP_NOCACHE windows (SD controller / RAM disk) are
 * not inherited across fork, so the backing store must be (re)established in
 * THIS process before read_fs().  That is the BSP's job: bsp_sd_init() both
 * registers the libsd callbacks and maps the windows.  On platforms with a
 * firmware ramdisk it re-maps the controller/RAM-disk windows while reusing
 * the card identification the kernel already published, so calling it per
 * child is a cheap remap, not a card re-probe.
 */
static void exec_ready_notify(int fd, uint8_t ready) {
    if(fd >= 0) {
        while(write(fd, &ready, sizeof(ready)) < 0) {
            /* A closed readiness pipe only means the parent stopped waiting. */
            break;
        }
        close(fd);
    }
}

static int32_t exec_from_storage(const char* prog, const char* cmdline,
        int ready_fd) {
    off_t sz;
    char* elf = read_fs(prog, &sz);
    if(elf == NULL) {
        klog("init: read_fs failed (%s)\n", prog);
        exec_ready_notify(ready_fd, 0);
        return -1;
    }

    /* Allocate shm and copy ELF image into it */
    int shm_id = shmget(0, (int)sz, 0666);
    if(shm_id <= 0) {
        klog("init: shmget failed (%s)\n", prog);
        free(elf);
        exec_ready_notify(ready_fd, 0);
        return -1;
    }
    uint8_t* shm_buf = (uint8_t*)shmat(shm_id, NULL, 0);
    if(shm_buf == NULL) {
        klog("init: shmat failed (%s)\n", prog);
        shmctl(shm_id, IPC_RMID, NULL);
        free(elf);
        exec_ready_notify(ready_fd, 0);
        return -1;
    }
    memcpy(shm_buf, elf, sz);
    free(elf);

    /* The kernel is ELF-free: parse the image here and hand it a
     * format-agnostic descriptor. */
    exec_img_t img;
    if(exec_img_parse(shm_buf, (uint32_t)sz, &img) != 0) {
        klog("init: bad ELF image (%s)\n", prog);
        shmdt(shm_buf);
        shmctl(shm_id, IPC_RMID, NULL);
        exec_ready_notify(ready_fd, 0);
        return -1;
    }

    /* The ELF is now independent of the source filesystem.  Notify the
     * parent before entering SYS_EXEC_IMG. */
    exec_ready_notify(ready_fd, 1);

    /* Keep the original command line so early daemons receive their options
     * (for example the USB block device and mount point).  The first argument
     * still identifies the ELF image loaded from the filesystem. */
    int res = proc_exec_img(cmdline, shm_id, &img);
    if(res != 0)
        klog("init: SYS_EXEC_IMG failed %d (%s)\n", res, prog);
    /* If exec fails, clean up shm */
    shmdt(shm_buf);
    shmctl(shm_id, IPC_RMID, NULL);
    return res;
}

#define ROOTFS_SD   0
#define ROOTFS_USB  1
#define ROOTFS_AUTO 2
#define ROOTFS_SELF 3
#define ROOTFS_NVME 4
#define ROOTFS_NET  5

static int _bootnet;
static int _ramfs_ready;
static int _direct_root;

/* Optional early PCIe owners survive switchroot.  Filter a duplicate entry
 * only when the early profile actually registered the host service. */
static int _pcie_owner_active;

static int write_all(int fd, const char* data, off_t size) {
    off_t done = 0;
    while(done < size) {
        ssize_t n = write(fd, data + done, (size_t)(size - done));
        if(n <= 0)
            return -1;
        done += n;
    }
    return 0;
}

static int make_init_without_pcied(const char* source, const char* target) {
    char text[8192];
    char filtered[8192];
    int source_fd = open(source, O_RDONLY);
    if(source_fd < 0) {
        klog("init: filter open failed %s\n", source);
        return -1;
    }
    ssize_t read_size = read(source_fd, text, sizeof(text));
    close(source_fd);
    if(read_size < 0 || read_size >= (ssize_t)sizeof(text)) {
        klog("init: filter read failed %s size=%d\n", source, (int)read_size);
        return -1;
    }
    off_t size = read_size;

    /* Build the filtered copy in memory first. */
    off_t out = 0;
    off_t line = 0;
    for(off_t i = 0; i <= size; i++) {
        if(i != size && text[i] != '\n')
            continue;
        off_t end = i < size ? i + 1 : i;
        int skip = 0;
        for(off_t j = line; j < i; j++) {
            if(j + (off_t)_pcied_len <= i &&
                    memcmp(text + j, _pcied_path, _pcied_len) == 0) {
                skip = 1;
                break;
            }
        }
        if(!skip) {
            memcpy(filtered + out, text + line, end - line);
            out += end - line;
        }
        line = end;
    }

    /* Steady-state boots re-filter the same profiles every time; the SD
     * write channel costs hundreds of ms per small file (and can stall for
     * seconds), so skip the rewrite when the existing copy already matches.
     * This also keeps the truncate-then-write window off the hot path. */
    int fd = open(target, O_RDONLY);
    if(fd >= 0) {
        char old[8192];
        ssize_t old_size = read(fd, old, sizeof(old));
        close(fd);
        if(old_size == out && memcmp(old, filtered, out) == 0)
            return 0;
    }

    fd = open(target, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if(fd < 0) {
        klog("init: filter target open failed %s\n", target);
        return -1;
    }
    int rc = write_all(fd, filtered, out);
    close(fd);
    return rc;
}

static const char* filtered_profile_path(const char* source,
        char* path, size_t path_size) {
    const char* name = strrchr(source, '/');
    name = name != NULL ? name + 1 : source;
    snprintf(path, path_size, "/etc/.%s.no-pcied", name);
    return path;
}

/* Create the filtered copies while init is still root.  switch_sys() drops
 * to the system uid before it executes persistent profiles, so doing this
 * lazily from run_init() would fail on a read-only /tmp or root-owned /etc. */
static void prepare_persistent_profiles(void) {
    char source[32];
    char target[64];
    for(int i = 0; i <= 8; i++) {
        if(i == 8)
            snprintf(source, sizeof(source), "/etc/init.rd");
        else
            snprintf(source, sizeof(source), "/etc/init%d.rd", i);
        if(access(source, R_OK) != 0)
            continue;
        filtered_profile_path(source, target, sizeof(target));
        if(make_init_without_pcied(source, target) != 0)
            klog("init: failed to prepare filtered profile %s\n", source);
    }
}

static int run_before_vfs_mode(const char* cmd, int wait_exit) {
    char prog[FS_FULL_NAME_MAX];
    int i = 0;
    while(cmd[i] != 0 && cmd[i] != ' ' && cmd[i] != '\t' &&
            i < FS_FULL_NAME_MAX - 1) {
        prog[i] = cmd[i];
        i++;
    }
    prog[i] = 0;

    int pid = fork();
    if(pid == 0) {
        int res = _ramfs_ready ? proc_exec(cmd) :
                exec_from_storage(prog, cmd, -1);
        if(res != 0) {
            klog("init: %s [failed]!\n", cmd);
            exit(-1);
        }
    }
    else if(pid < 0) {
        klog("init: %s [failed]!\n", cmd);
        return -1;
    }
    else if(wait_exit) {
        ewok_waitpid(pid);
    }
    else if(ipc_wait_ready(pid) != 0) {
        klog("init: %s [failed]!\n", cmd);
        return -1;
    }
    return 0;
}

static int run_before_vfs(const char* cmd) {
    return run_before_vfs_mode(cmd, 0);
}

/* Start a daemon through the mounted VFS (after switchroot): unlike
 * run_before_vfs(), do not go through read_fs()/the raw boot storage path. */
static int start_driver_vfs(const char* cmd) {
    int pid = fork();
    if(pid == 0) {
        proc_detach();
        if(proc_exec(cmd) != 0)
            exit(-1);
    }
    else if(pid > 0) {
        (void)ipc_wait_ready_timeout(pid, 5 * 1000 * 1000);
    }
    return pid < 0 ? -1 : 0;
}

static int run_before_vfs_sync(const char* cmd) {
    return run_before_vfs_mode(cmd, 1);
}

/* kernel.conf is part of the boot image, so the rootfs choice is available
 * before the persistent SD filesystem or USB VFS mount exists. */
static int rootfs_policy(void) {
    off_t size = 0;
    char* conf = (char*)read_fs("/etc/kernel/kernel.conf", &size);
    int policy = ROOTFS_AUTO;
    _bootnet = 0;
    if(conf == NULL)
        return policy;
    for(off_t i = 0; i < size; ) {
        off_t end = i;
        while(end < size && conf[end] != '\n')
            end++;
        off_t p = i;
        while(p < end && (conf[p] == ' ' || conf[p] == '\t')) p++;
        if(p + 6 <= end && memcmp(conf + p, "rootfs", 6) == 0) {
            const char* v = conf + p + 6;
            while(v < conf + end && (*v == ' ' || *v == '\t' || *v == '=')) v++;
            if(end - (v - conf) >= 2 && strncmp(v, "sd", 2) == 0) policy = ROOTFS_SD;
            else if(end - (v - conf) >= 3 && strncmp(v, "usb", 3) == 0) policy = ROOTFS_USB;
            else if(end - (v - conf) >= 4 && strncmp(v, "self", 4) == 0) policy = ROOTFS_SELF;
            else if(end - (v - conf) >= 4 && strncmp(v, "nvme", 4) == 0) policy = ROOTFS_NVME;
            else if(end - (v - conf) >= 4 && strncmp(v, "auto", 4) == 0) policy = 2;
            /* Continue scanning for optional bootnet=1 recovery setting. */
        }
        if(p + 7 <= end && memcmp(conf + p, "bootnet", 7) == 0) {
            const char* v = conf + p + 7;
            while(v < conf + end && (*v == ' ' || *v == '\t' || *v == '=')) v++;
            if(v < conf + end && *v == '1')
                _bootnet = 1;
        }
        i = end + (end < size ? 1 : 0);
    }
    free(conf);
    return policy;
}

static int profile_starts_usbhostd(void) {
    char text[8192];
    for(int i = 0; i <= 8; i++) {
        char path[32];
        if(i == 8)
            snprintf(path, sizeof(path), "/etc/init.rd");
        else
            snprintf(path, sizeof(path), "/etc/init%d.rd", i);
        int fd = open(path, O_RDONLY);
        if(fd < 0)
            continue;
        ssize_t n = read(fd, text, sizeof(text) - 1);
        close(fd);
        if(n <= 0)
            continue;
        text[n] = 0;
        for(ssize_t p = 0; p < n; ) {
            ssize_t end = p;
            while(end < n && text[end] != '\n')
                end++;
            ssize_t q = p;
            while(q < end && (text[q] == ' ' || text[q] == '\t'))
                q++;
            if(q < end && text[q] != '#' && text[q] != 0) {
                for(ssize_t j = q; j + 8 <= end; j++) {
                    if(memcmp(text + j, "usbhostd", 8) == 0)
                        return 1;
                }
            }
            p = end + (end < n ? 1 : 0);
        }
    }
    return 0;
}

static int start_usb_host(void) {
    char cmd[FS_FULL_NAME_MAX];
    /* A boot profile or persistent profile may already start a usbhostd
     * (Strix Halo mounts it at /dev/hid0); switchroot keeps the daemon alive
     * and owning the controller.  A second instance runs bsp_usb_init() again
     * and resets xHCI underneath the first one, which wedges the bus. */
    if(dev_get_pid("/dev/usb0") > 0) {
        klog("init: usb host already running\n");
        return 0;
    }
    if(profile_starts_usbhostd()) {
        klog("init: usbhostd is started by root profile\n");
        return 0;
    }
    snprintf(cmd, sizeof(cmd), "/drivers/%s/usbhostd /dev/usb0 --no-msc-mount",
            bsp_init_driver_dir());
    return run_before_vfs(cmd);
}

static int start_pcie_owner(void) {
    char cmd[FS_FULL_NAME_MAX];
    snprintf(cmd, sizeof(cmd), "%s /dev/pcie0", _pcied_path);
    return run_before_vfs(cmd);
}

static int start_bootfs(void) {
    /* Boot the BOOT_ONLY initramfs through sdfsd's bootfs mode: bootfs_map()
     * maps the firmware ramdisk directly, so a USB-only boot (no card in the
     * SD slot) can still mount the boot image.  The plain "sdfsd" form probes
     * the physical SD card instead and fails without one, killing the boot
     * before the USB rootfs is ever tried.  The mount also carries the
     * "bootfs:" descriptor switchroot() requires when it moves this
     * filesystem to /boot. */
    return run_before_vfs("/sbin/sdfsd -b /");
}

static void set_usb_automount(int on) {
    fsinfo_t info;
    proto_t in;
    if(vfs_get_by_name("/dev/usb0", &info) != 0)
        return;
    PF->init(&in)->addi(&in, on);
    (void)dev_cntl_by_pid(info.mount_pid, USBMSC_CMD_AUTOMOUNT, &in, NULL);
    PF->clear(&in);
}

static void enable_usb_automount(void) {
    set_usb_automount(1);
}

static int try_usb_rootfs(void) {
    /* The boot USB is an ext3 rootfs.  Reuse the ext3 VFS server used by SD;
     * usbfat32fsd remains available for ordinary FAT32 removable media.
     * usbhostd may already be running with automount on (a boot profile can
     * start it before the rootfs policy is known): a FAT32 mount daemon
     * racing the probe would contend for the shared MSC transport, so keep
     * automount off while sdfsd takes the disk.  The caller re-enables it
     * after switchroot when the USB disk is not the root. */
    set_usb_automount(0);
    int ret = run_before_vfs("/sbin/sdfsd -u /dev/usb0 /");
    if(ret != 0)
        set_usb_automount(1);
    return ret;
}

/* NVMe rootfs: sdfsd -n mounts the first ext3 partition of the NVMe disk
 * straight from the boot RAMFS (the block backend is linked into sdfsd via
 * the machine's libbsp, and the controller enumeration comes from the
 * /dev/pcie0 snapshot pcied published above).  The network rootfs backend
 * is still missing; it stays explicit in the selector so adding it later
 * cannot silently change the established order. */
static int try_nvme_rootfs(void) {
    return run_before_vfs("/sbin/sdfsd -n /");
}

static int try_net_rootfs(void) {
    klog("init: network rootfs backend unavailable, continuing\n");
    return -1;
}

static const char* rootfs_name(int selected) {
    switch (selected) {
    case ROOTFS_SD: return "sd";
    case ROOTFS_USB: return "usb";
    case ROOTFS_SELF: return "self";
    case ROOTFS_NVME: return "nvme";
    case ROOTFS_NET: return "net";
    default: return "none";
    }
}

static int select_rootfs(int policy, int* usb_host_out, int* usb_root_out) {
    uint32_t self = bsp_init_boot_source();
    int usb_host = 0;
    int usb_root = 0;
    int selected = -1;

    if (policy == ROOTFS_SD) {
        selected = run_before_vfs("/sbin/sdfsd") == 0 ? ROOTFS_SD : -1;
    } else if (policy == ROOTFS_USB) {
        if (start_usb_host() == 0) {
            usb_host = 1;
            if (try_usb_rootfs() == 0) {
                usb_root = 1;
                selected = ROOTFS_USB;
            }
        }
    } else if (policy == ROOTFS_NVME) {
        /* NVMe first; a missing NVMe (slot empty, link down) must not
         * dead-end the boot -- continue with the established order. */
        if (try_nvme_rootfs() == 0) {
            selected = ROOTFS_NVME;
        } else {
            if (run_before_vfs("/sbin/sdfsd") == 0)
                selected = ROOTFS_SD;
            else if (start_usb_host() == 0 && try_usb_rootfs() == 0) {
                usb_host = 1;
                selected = ROOTFS_USB;
            } else if (try_net_rootfs() == 0)
                selected = ROOTFS_NET;
        }
    } else {
        /* Self first, followed by the fixed cross-device order.  Duplicate
         * backends are skipped because the daemon represents the whole class
         * of devices currently visible to the machine. */
        uint32_t order[5];
        order[0] = self;
        order[1] = BSP_BOOT_SOURCE_SD;
        order[2] = BSP_BOOT_SOURCE_USB;
        order[3] = BSP_BOOT_SOURCE_NVME;
        order[4] = BSP_BOOT_SOURCE_NET;
        int tried_sd = 0, tried_usb = 0, tried_nvme = 0, tried_net = 0;
        for (int i = 0; i < 5 && selected < 0; i++) {
            uint32_t source = order[i];
            if (source == BSP_BOOT_SOURCE_SD) {
                if (tried_sd++)
                    continue;
                if (run_before_vfs("/sbin/sdfsd") == 0)
                    selected = ROOTFS_SD;
            } else if (source == BSP_BOOT_SOURCE_USB) {
                if (tried_usb++)
                    continue;
                if (!usb_host && start_usb_host() == 0)
                    usb_host = 1;
                if (usb_host && try_usb_rootfs() == 0) {
                    usb_root = 1;
                    selected = ROOTFS_USB;
                }
            } else if (source == BSP_BOOT_SOURCE_NVME) {
                if (!tried_nvme++ && try_nvme_rootfs() == 0)
                    selected = ROOTFS_NVME;
            } else if (source == BSP_BOOT_SOURCE_NET) {
                if (!tried_net++)
                    (void)try_net_rootfs();
            }
        }
    }
    *usb_host_out = usb_host;
    *usb_root_out = usb_root;
    return selected;
}

static int run_init(const char* init_file) {
    if(access(init_file, R_OK) != 0) {
        return -1;
    }

    const char* exec_file = init_file;
    char filtered_file[64];
    if(_pcie_owner_active && strcmp(init_file, "/etc/init.ramfs.rd") != 0) {
        filtered_profile_path(init_file, filtered_file, sizeof(filtered_file));
        if(access(filtered_file, R_OK) == 0) {
            exec_file = filtered_file;
        } else {
            klog("init: filtered profile missing %s\n", filtered_file);
            return -1;
        }
    }

    int pid = fork();
    if(pid == 0) {
        char cmd[FS_FULL_NAME_MAX];
        snprintf(cmd, FS_FULL_NAME_MAX-1, "/bin/shell %s", exec_file);
        if(proc_exec(cmd) != 0) {
            exit(-1);
        }
    }
    else {
        ewok_waitpid(pid);
    }
    return 0;
}

static void switch_sys(int32_t u_id, int32_t g_id) {
    char initfile[32];
    uint8_t i = 0;

    setuid(u_id);
    setgid(g_id);

    /* Expose the kernel trace ring as tracefs for every boot profile
     * (basic/gui/xwin) when the generic driver is present. */
    if(access("/drivers/tracefsd", X_OK) == 0 &&
       access("/sys/kernel/tracing/tracing_on", R_OK) != 0)
        (void)start_driver_vfs("/drivers/tracefsd /sys/kernel/tracing");

    while(i < 8) {
        snprintf(initfile, 31, "/etc/init%d.rd", i);
        if(run_init(initfile) != 0)
            break;
        i++;
    }
    run_init("/etc/init.rd");
}

static void idle(void) {
    /* Wait clock-gated in the kernel (one WFI per call) instead of spinning
     * at EL0: the hot spin kept every idle core at full frequency between
     * IRQs and was the residual sleep-power floor. The IRQ-tail idle hook
     * still PSCI-parks the core when powerd has armed the gate. An old
     * kernel without SYS_IDLE_WFI answers -1; fall back to a slow sleep so
     * a mismatched pair never hot-spins either. */
    while(1) {
        if(syscall0(SYS_IDLE_WFI) != 0)
            usleep(10000);
    }
}

/* The boot RAMFS cannot mount the persistent rootfs (no backend succeeded or
 * switchroot failed): bring up a serial rescue console directly -- the boot
 * image's /etc is read-only, so this must not depend on writing script
 * files.  Init idles afterwards and must not return: it is the first user
 * process. */
static void rescue_shell(void) {
    char cmd[FS_FULL_NAME_MAX];
    klog("init: starting rescue shell\n");
    snprintf(cmd, sizeof(cmd), "/drivers/%s/%s /dev/tty0",
            bsp_init_driver_dir(), bsp_init_serial_driver());
    run_before_vfs(cmd);
    if(ipc_serv_get(IPC_SERV_SESSIOND) < 0)
        run_before_vfs("/sbin/sessiond");
    run_before_vfs_sync("/bin/bgrun /bin/session -r -t /dev/tty0");
    while(true)
        usleep(100000);
}

int main(int argc, char** argv) {
    _ramfs_ready = argc > 1 && strcmp(argv[1], "--ramfs-ready") == 0;
    _direct_root = argc > 1 && strcmp(argv[1], "--direct-root") == 0;

    if(((int16_t)getuid()) > 0) {
        klog("process 'init' can only loaded with root!\n");
        return -1;
    }

    if(getpid() != 0) //not first proc, must be cpu core idle
        idle();

    cap_policy_install_defaults();

    snprintf(_pcied_path, sizeof(_pcied_path), "/drivers/%s/pcied",
            bsp_init_driver_dir());
    _pcied_len = strlen(_pcied_path);

    /* /sbin/boot already brought up core, vfsd and the boot RAMFS before it
     * re-executed init with --ramfs-ready; --direct-root means no firmware
     * boot image exists and sdfsd has to serve the persistent rootfs itself. */
    if(!_ramfs_ready &&
            (run_before_vfs("/sbin/core") != 0 ||
             run_before_vfs("/sbin/vfsd") != 0))
        return -1;
    if(_direct_root && run_before_vfs("/sbin/sdfsd") != 0)
        return -1;

    if(!_direct_root && bsp_init_has_bootfs()) {
        /* Mount the boot image at the initial root long enough to execute its
         * early profile.  The same daemon is moved to /boot after the persistent
         * rootfs replaces that initial root. */
        if(!_ramfs_ready && start_bootfs() != 0)
            return -1;
        /* core/vfsd are up and the boot filesystem is mounted at /: every
         * later command can be executed through the VFS.  Falling back to
         * read_fs in a forked child would call bsp_sd_init() and re-derive
         * the storage stack from the disk -- on an NVMe root just mounted by
         * sdfsd -n that reinitialises (resets) the controller under its live
         * queues. */
        _ramfs_ready = 1;
        /* On platforms whose PCIe bring-up power-cycles a module shared with
         * the USB bus (WLAN on PCIe, BT on USB), the cold-cycle churns the bus
         * while the early usbhostd is scanning it, and transient read failures
         * leak into a USB rootfs boot.  Bring the PCIe owner up before the USB
         * host's first root-hub scan for every rootfs source; the persistent
         * profiles' pcied line is filtered once /dev/pcie0 is owned. */
        if(bsp_init_early_pcie_owner()) {
            if(start_pcie_owner() == 0)
                klog("init: PCIe owner ready before USB host\n");
        }
        if(run_init("/etc/init.ramfs.rd") != 0)
            klog("init: boot init profile unavailable\n");
        _pcie_owner_active = dev_get_pid("/dev/pcie0") > 0;
        int policy = rootfs_policy();
        int usb_host = 0;
        int usb_root = 0;
        if(policy == ROOTFS_SELF) {
            /* The boot profile starts usbhostd with --no-msc-mount so a USB
             * rootfs probe never has an automount client on the MSC
             * transport.  Self-root never probes one, so turn removable-media
             * automount back on for the desktop/rescue console. */
            enable_usb_automount();
            /* Two self-root shapes:
             * - a full UI image packs the complete graphical system into the
             *   boot RAMFS: run its xwin profile straight from the RAMFS --
             *   nothing on any rootfs device is touched;
             * - the bare bootstrap image packs no profile: keep the boot RAMFS
             *   and drop to the serial rescue console (maintenance mode for
             *   validating freshly built drivers). */
            if(access("/etc/init.rd", R_OK) == 0) {
                klog("init: rootfs=self; boot RAMFS carries the full UI\n");
                /* SELF images ship /etc/init.rd WITHOUT the pcied line (pcied
                 * already owns /dev/pcie0 from init.ramfs.rd) plus the matching
                 * /etc/.init.rd.no-pcied copy that run_init's filter looks for.
                 * Do NOT call prepare_persistent_profiles() here: the bootfs
                 * write truncates the copy on failure and a half-written profile
                 * silently kills the UI. */
                if(access(CAP_CONF_FILE, R_OK) == 0) {
                    cap_policy_load(CAP_CONF_FILE);
                    cap_policy_install(); /* kernel grants caps at matching exec */
                    switch_sys(1, 1); //run with sys user
                }
                else {
                    switch_sys(0, 0); //run with root user
                }
                klog("init: self-root UI profile exited\n");
                rescue_shell();
            }
            else {
                klog("init: rootfs=self; keeping boot RAMFS, switchroot skipped\n");
                rescue_shell();
            }
            while(true)
                usleep(100000);
        } else {
            int selected = select_rootfs(policy, &usb_host, &usb_root);
            if(selected < 0) {
                klog("init: no rootfs backend succeeded\n");
                rescue_shell();
                return -1;
            }
            klog("init: rootfs selected=%s bootnet=%d\n",
                    rootfs_name(selected), _bootnet);
        }
        if(policy != ROOTFS_SELF && _bootnet) {
            /* Recovery profile: start the network from the boot image after the
             * SD VFS is available, so SSH remains usable even if an older SD
             * init script cannot reach its normal network stage. */
            (void)run_before_vfs("/drivers/timerd");
            (void)run_before_vfs("/drivers/piped /dev/pipe0");
            char net_cmd[FS_FULL_NAME_MAX];
            snprintf(net_cmd, sizeof(net_cmd), "/drivers/%s/net /dev/eth0",
                    bsp_init_driver_dir());
            (void)run_before_vfs(net_cmd);
            (void)run_before_vfs("/drivers/netd /dev/net0 /dev/eth0");
            /* sshd delegates password validation to sessiond.  Start it from
             * the boot image as well, so the recovery profile remains usable
             * even when the persistent rootfs has an older init script. */
            (void)run_before_vfs("/sbin/sessiond --recovery");
            (void)run_before_vfs("/sbin/sshd");
        }
        if(policy != ROOTFS_SELF) {
            /* Move the boot filesystem to /boot and all device mounts from the
             * RAMFS namespace into the new root's /dev. */
            if(run_before_vfs_sync("/sbin/switchroot") != 0) {
                klog("init: switchroot failed\n");
                rescue_shell();
                return -1;
            }
            /* For an SD root, finish the PCIe power/link transaction before
             * publishing /dev/usb0 when the platform requires the early PCIe
             * owner: starting usbhostd first lets its root-hub worker reset /
             * re-enumerate a shared WLAN/BT function while the PCIe link is
             * training.  USB-root booting already needs usbhostd before
             * switchroot and is unchanged. */
            if(bsp_init_early_pcie_owner()) {
                if (!usb_host && !_pcie_owner_active) {
                    if (start_pcie_owner() == 0) {
                        _pcie_owner_active = 1;
                        klog("init: PCIe owner ready before USB host\n");
                    } else {
                        klog("init: PCIe owner failed before USB host\n");
                    }
                }
            }
            /* A USB host used only for automounting starts in the persistent root.
             * A host that supplied the USB rootfs was already moved by switchroot. */
            if(!usb_host)
                (void)start_usb_host();
            if(!usb_root)
                enable_usb_automount();
        }
        if(_pcie_owner_active)
            prepare_persistent_profiles();
    } else if(!_direct_root) {
        if(run_before_vfs("/sbin/sdfsd") != 0)
            return -1;
    }

    if(access(CAP_CONF_FILE, R_OK) == 0) { /* no policy file: no cap setup */
        cap_policy_load(CAP_CONF_FILE);
        cap_policy_install(); /* kernel grants the caps at every matching exec */
        switch_sys(1, 1); //run with sys user
    }
    else {
        switch_sys(0, 0); //run with root user
    }

    while(true)
        usleep(100000);
    return 0;
}
