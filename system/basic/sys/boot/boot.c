#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/shm.h>
#include <ewoksys/syscall.h>
#include <ewoksys/klog.h>
#include <ewoksys/ipc.h>
#include <ewoksys/proc.h>
#include <ewoksys/wait.h>
#include <sd/sd.h>
#include <ext3/ext3fs.h>
#include <bsp/bsp_sd.h>
#include <bsp/bsp_bootfs.h>

#define BOOT_PATH_MAX 256
#define BOOT_BUFFER_SIZE (8 * 1024 * 1024)

extern void* read_fs(const char* fname, off_t* size);

typedef struct {
    const char* path;
    uint8_t* data;
    uint32_t size;
    uint16_t mode;
    uint16_t uid;
    uint16_t gid;
    int optional;
} boot_file_t;

static boot_file_t _files[] = {
    {"/etc/kernel/kernel.conf", NULL, 0, 0, 0, 0, 0},
    {"/etc/passwd", NULL, 0, 0, 0, 0, 0},
    {"/etc/group", NULL, 0, 0, 0, 0, 0},
    {"/etc/shadow", NULL, 0, 0, 0, 0, 1},
    {"/etc/init.ramfs.rd", NULL, 0, 0, 0, 0, 0},
    {"/sbin/init", NULL, 0, 0, 0, 0, 0},
    {"/sbin/core", NULL, 0, 0, 0, 0, 0},
    {"/sbin/vfsd", NULL, 0, 0, 0, 0, 0},
    {"/sbin/sdfsd", NULL, 0, 0, 0, 0, 0},
    {"/sbin/switchroot", NULL, 0, 0, 0, 0, 0},
    {"/sbin/sessiond", NULL, 0, 0, 0, 0, 0},
    {"/bin/ipcserv", NULL, 0, 0, 0, 0, 0},
    {"/bin/shell", NULL, 0, 0, 0, 0, 0},
    {"/bin/login", NULL, 0, 0, 0, 0, 0},
    {"/bin/session", NULL, 0, 0, 0, 0, 0},
    {"/bin/bgrun", NULL, 0, 0, 0, 0, 0},
    {"/drivers/virt/ttyd", NULL, 0, 0, 0, 0, 0},
    {"/drivers/timerd", NULL, 0, 0, 0, 0, 0},
    {"/drivers/piped", NULL, 0, 0, 0, 0, 0},
    {"/drivers/ramfsd", NULL, 0, 0, 0, 0, 0},
    {"/drivers/nulld", NULL, 0, 0, 0, 0, 0},
};

static void exec_ready_notify(int fd, uint8_t ready) {
    if(fd >= 0) {
        while(write(fd, &ready, sizeof(ready)) < 0)
            break;
        close(fd);
    }
}

static int32_t exec_from_storage(const char* prog, const char* cmdline,
        int ready_fd) {
    off_t size;
    char* elf = read_fs(prog, &size);
    if(elf == NULL) {
        klog("boot: read_fs failed (%s)\n", prog);
        exec_ready_notify(ready_fd, 0);
        return -1;
    }
    int shm_id = shmget(0, (int)size, 0666);
    if(shm_id <= 0) {
        free(elf);
        exec_ready_notify(ready_fd, 0);
        return -1;
    }
    uint8_t* shm_buf = shmat(shm_id, NULL, 0);
    if(shm_buf == NULL) {
        shmctl(shm_id, IPC_RMID, NULL);
        free(elf);
        exec_ready_notify(ready_fd, 0);
        return -1;
    }
    memcpy(shm_buf, elf, size);
    free(elf);
    /* The kernel is ELF-free: parse the image here and hand it a
     * format-agnostic descriptor. */
    exec_img_t img;
    if(exec_img_parse(shm_buf, (uint32_t)size, &img) != 0) {
        klog("boot: bad ELF image (%s)\n", prog);
        shmdt(shm_buf);
        shmctl(shm_id, IPC_RMID, NULL);
        exec_ready_notify(ready_fd, 0);
        return -1;
    }
    exec_ready_notify(ready_fd, 1);
    int res = proc_exec_img(cmdline, shm_id, &img);
    if(res != 0)
        klog("boot: SYS_EXEC_IMG failed %d (%s)\n", res, prog);
    shmdt(shm_buf);
    shmctl(shm_id, IPC_RMID, NULL);
    return res;
}

static int run_before_vfs(const char* cmd) {
    char prog[BOOT_PATH_MAX];
    uint32_t i = 0;
    while(cmd[i] != 0 && cmd[i] != ' ' && cmd[i] != '\t' &&
            i + 1 < sizeof(prog)) {
        prog[i] = cmd[i];
        i++;
    }
    prog[i] = 0;

    int pid = fork();
    if(pid == 0) {
        if(exec_from_storage(prog, cmd, -1) != 0)
            exit(-1);
    } else if(pid < 0) {
        return -1;
    } else if(ipc_wait_ready(pid) != 0) {
        return -1;
    }
    return 0;
}

static void free_files(void) {
    for(uint32_t i = 0; i < sizeof(_files) / sizeof(_files[0]); i++) {
        free(_files[i].data);
        _files[i].data = NULL;
    }
}

static int load_rootfs_files(void) {
    ext3_t root;
    if(bsp_sd_init() != 0) {
        klog("boot: rootfs block init failed\n");
        return -1;
    }
    if(ext3_init_ex2(&root, sd_read, sd_read_blocks,
            sd_write, sd_write_blocks, bsp_sd_flush, BOOT_BUFFER_SIZE) != 0) {
        klog("boot: rootfs ext3 init/recovery failed\n");
        sd_quit();
        return -1;
    }

    uint32_t loaded = 0;
    uint32_t total = 0;
    for(uint32_t i = 0; i < sizeof(_files) / sizeof(_files[0]); i++) {
        EXT3_INODE node;
        if(ext3_node_by_fname(&root, _files[i].path, &node) != 0) {
            if(_files[i].optional)
                continue;
            klog("boot: rootfs file missing (%s)\n", _files[i].path);
            goto failed;
        }
        off_t size = 0;
        uint8_t* data = ext3_readfile(&root, _files[i].path, &size);
        if(data == NULL || size < 0 || (uint64_t)size > UINT32_MAX) {
            free(data);
            klog("boot: rootfs read failed (%s)\n", _files[i].path);
            goto failed;
        }
        _files[i].data = data;
        _files[i].size = (uint32_t)size;
        _files[i].mode = node.i_mode & 0777;
        _files[i].uid = node.i_uid;
        _files[i].gid = node.i_gid;
        loaded++;
        total += _files[i].size;
    }
    ext3_quit(&root);
    sd_quit();
    klog("boot: rootfs loaded %u files (%u bytes)\n", loaded, total);
    return 0;

failed:
    ext3_quit(&root);
    sd_quit();
    free_files();
    return -1;
}

static int ensure_dir(ext3_t* fs, const char* path) {
    char current[BOOT_PATH_MAX] = "";
    const char* p = path;
    uint32_t ino = 2;

    while(*p != 0) {
        while(*p == '/')
            p++;
        if(*p == 0)
            break;
        const char* start = p;
        while(*p != 0 && *p != '/')
            p++;
        uint32_t len = (uint32_t)(p - start);
        if(len + 1 >= sizeof(current) - strlen(current))
            return -1;
        if(current[0] != 0)
            strcat(current, "/");
        strncat(current, start, len);

        uint32_t next = ext3_ino_by_fname(fs, current, NULL);
        if(next == 0) {
            EXT3_INODE parent;
            if(ext3_node_by_ino(fs, ino, &parent) != 0)
                return -1;
            char name[BOOT_PATH_MAX];
            memcpy(name, start, len);
            name[len] = 0;
            int32_t created = ext3_create_dir(fs, ino, &parent, name, 0, 0, 0755);
            if(created <= 0)
                return -1;
            next = (uint32_t)created;
        }
        ino = next;
    }
    return 0;
}

static int parent_path(const char* path, char* parent, uint32_t size) {
    const char* slash = strrchr(path, '/');
    if(slash == NULL)
        return -1;
    uint32_t len = slash == path ? 1 : (uint32_t)(slash - path);
    if(len + 1 > size)
        return -1;
    memcpy(parent, path, len);
    parent[len] = 0;
    return 0;
}

static int write_ramfs_file(ext3_t* fs, const boot_file_t* file) {
    char parent[BOOT_PATH_MAX];
    if(parent_path(file->path, parent, sizeof(parent)) != 0 ||
            ensure_dir(fs, parent) != 0)
        return -1;
    uint32_t father = ext3_ino_by_fname(fs, parent, NULL);
    if(father == 0)
        return -1;
    EXT3_INODE father_node;
    if(ext3_node_by_ino(fs, father, &father_node) != 0)
        return -1;

    const char* name = strrchr(file->path, '/') + 1;
    if(ext3_ino_by_fname(fs, file->path, NULL) != 0 &&
            ext3_unlink(fs, file->path) != 0)
        return -1;
    int32_t ino = ext3_create_file(fs, father, &father_node, name,
            file->uid, file->gid, file->mode);
    if(ino <= 0)
        return -1;
    EXT3_INODE node;
    if(ext3_node_by_ino(fs, (uint32_t)ino, &node) != 0)
        return -1;
    int32_t written = ext3_write_ino(fs, (uint32_t)ino, &node,
            (const char*)file->data, (int32_t)file->size, 0);
    if(written != (int32_t)file->size)
        return -1;
    return ext3_put_node(fs, (uint32_t)ino, &node);
}

static int populate_ramfs(void) {
    ext3_t ram;
    if(ext3_init_ex2(&ram, bsp_bootfs_read_block, bsp_bootfs_read_blocks,
            bsp_bootfs_write_block, bsp_bootfs_write_blocks,
            NULL, BOOT_BUFFER_SIZE) != 0) {
        klog("boot: initramfs ext3 init failed\n");
        return -1;
    }

    uint32_t written = 0;
    for(uint32_t i = 0; i < sizeof(_files) / sizeof(_files[0]); i++) {
        if(_files[i].data == NULL)
            continue;
        if(write_ramfs_file(&ram, &_files[i]) != 0) {
            klog("boot: initramfs write failed (%s)\n", _files[i].path);
            ext3_quit(&ram);
            return -1;
        }
        written++;
    }
    if(ext3_commit(&ram) != 0) {
        klog("boot: initramfs commit failed\n");
        ext3_quit(&ram);
        return -1;
    }
    ext3_quit(&ram);
    klog("boot: initramfs populated %u files\n", written);
    return 0;
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    if(getpid() != 0)
        for(;;);

    if(bsp_bootfs_map() != 0) {
        klog("boot: no firmware initramfs; using standard init\n");
        if(exec_from_storage("/sbin/init", "/sbin/init --direct-root", -1) != 0)
            for(;;);
    }
    if(load_rootfs_files() != 0 || populate_ramfs() != 0) {
        bsp_bootfs_unmap();
        free_files();
        for(;;);
    }
    bsp_bootfs_unmap();
    free_files();

    if(run_before_vfs("/sbin/core") != 0 ||
            run_before_vfs("/sbin/vfsd") != 0 ||
            run_before_vfs("/sbin/sdfsd -b /") != 0) {
        klog("boot: RAM root startup failed\n");
        for(;;);
    }
    klog("boot: RAM root ready\n");
    if(exec_from_storage("/sbin/init", "/sbin/init --ramfs-ready", -1) != 0)
        for(;;);
    for(;;);
}
