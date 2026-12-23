#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <ewoksys/vfs.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/klog.h>
#include <ewoksys/ipc.h>
#include <ewoksys/mtp.h>

#define MTP_ROOT_PARENT 0xFFFFFFFFu
#define MTP_SEND_CHUNK  (1024u * 1024u)

typedef struct mtp_file {
    char name[MTP_MAX_NAME];
    uint32_t handle;
    uint64_t size;
    bool dirty;
    uint8_t* wbuf;
    size_t wcap;
    struct mtp_file* next;
} mtp_file_t;

static int _usb_pid = -1;
static mtp_info_t _info;
static mtp_file_t* _files;

static mtp_file_t* node_of(fsinfo_t* info) {
    return (mtp_file_t*)(ewokos_addr_t)info->data;
}

static mtp_file_t* find_file(const char* name) {
    for (mtp_file_t* f = _files; f != NULL; f = f->next) {
        if (strcmp(f->name, name) == 0)
            return f;
    }
    return NULL;
}

static void fill_file_info(fsinfo_t* info, mtp_file_t* f) {
    memset(info, 0, sizeof(fsinfo_t));
    size_t n = strlen(f->name);
    if (n >= FS_NODE_NAME_MAX)
        n = FS_NODE_NAME_MAX - 1;
    memcpy(info->name, f->name, n);
    info->name[n] = 0;
    info->type = FS_TYPE_FILE;
    info->data = (ewokos_addr_t)f;
    info->stat.size = (off_t)f->size;
    info->stat.mode = 0777 | 0x8000;
    info->stat.links_count = 1;
}

static int mtp_get_info(void) {
    proto_t in, out;
    PF->init(&in);
    PF->init(&out);
    int rc = dev_cntl_by_pid(_usb_pid, MTP_CMD_INFO, &in, &out);
    int ok = -1;
    if (rc == 0) {
        int32_t sz = 0;
        void* p = proto_read(&out, &sz);
        if (p != NULL && sz == (int32_t)sizeof(_info)) {
            memcpy(&_info, p, sizeof(_info));
            ok = _info.present ? 0 : -1;
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return ok;
}

static int mtp_get_objinfo(uint32_t handle, mtp_objinfo_t* oi) {
    proto_t in, out;
    PF->init(&in)->addi(&in, (int)handle);
    PF->init(&out);
    int rc = dev_cntl_by_pid(_usb_pid, MTP_CMD_OBJINFO, &in, &out);
    int ok = -1;
    if (rc == 0) {
        int32_t sz = 0;
        void* p = proto_read(&out, &sz);
        if (p != NULL && sz == (int32_t)sizeof(*oi)) {
            memcpy(oi, p, sizeof(*oi));
            ok = 0;
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return ok;
}

static int mtp_list_handles(uint32_t parent, uint32_t* handles, int max,
        int* count) {
    proto_t in, out;
    PF->init(&in)->addi(&in, (int)_info.storage_id)->addi(&in, (int)parent);
    PF->init(&out);
    int rc = dev_cntl_by_pid(_usb_pid, MTP_CMD_HANDLES, &in, &out);
    *count = 0;
    if (rc != 0) {
        PF->clear(&in);
        PF->clear(&out);
        return -1;
    }
    int n = proto_read_int(&out);
    if (n < 0)
        n = 0;
    if (n > max)
        n = max;
    for (int i = 0; i < n; ++i)
        handles[i] = (uint32_t)proto_read_int(&out);
    *count = n;
    PF->clear(&in);
    PF->clear(&out);
    return 0;
}

static int mtp_read_file(uint32_t handle, uint32_t offset, void* buf,
        uint32_t len, int* got) {
    proto_t in, out;
    PF->init(&in)->addi(&in, (int)handle)->addi(&in, (int)offset)->
            addi(&in, (int)len);
    PF->init(&out);
    int rc = dev_cntl_by_pid(_usb_pid, MTP_CMD_READ, &in, &out);
    *got = 0;
    if (rc == 0) {
        int32_t sz = 0;
        void* p = proto_read(&out, &sz);
        if (p != NULL && sz > 0) {
            if ((uint32_t)sz > len)
                sz = (int32_t)len;
            memcpy(buf, p, (size_t)sz);
            *got = sz;
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return rc;
}

static int mtp_send_begin(uint32_t parent, const char* name, uint32_t size,
        uint32_t* handle) {
    proto_t in, out;
    PF->init(&in)->addi(&in, (int)parent)->addi(&in, (int)size)->
            add(&in, (void*)name, (int)strlen(name));
    PF->init(&out);
    int rc = dev_cntl_by_pid(_usb_pid, MTP_CMD_SEND_BEGIN, &in, &out);
    int ok = -1;
    if (rc == 0) {
        *handle = (uint32_t)proto_read_int(&out);
        ok = 0;
    }
    PF->clear(&in);
    PF->clear(&out);
    return ok;
}

static int mtp_send_data(const void* buf, uint32_t len) {
    proto_t in, out;
    PF->init(&in)->add(&in, (void*)buf, (int)len);
    PF->init(&out);
    int rc = dev_cntl_by_pid(_usb_pid, MTP_CMD_SEND_DATA, &in, &out);
    PF->clear(&in);
    PF->clear(&out);
    return rc;
}

static int mtp_send_end(uint32_t* handle) {
    proto_t in, out;
    PF->init(&in);
    PF->init(&out);
    int rc = dev_cntl_by_pid(_usb_pid, MTP_CMD_SEND_END, &in, &out);
    int ok = -1;
    if (rc == 0) {
        *handle = (uint32_t)proto_read_int(&out);
        ok = 0;
    }
    PF->clear(&in);
    PF->clear(&out);
    return ok;
}

static int mtp_delete_file(uint32_t handle) {
    proto_t in, out;
    PF->init(&in)->addi(&in, (int)handle);
    PF->init(&out);
    int rc = dev_cntl_by_pid(_usb_pid, MTP_CMD_DELETE, &in, &out);
    PF->clear(&in);
    PF->clear(&out);
    return rc;
}

static int mtp_file_flush(mtp_file_t* f) {
    if (f == NULL || !f->dirty)
        return 0;
    if (f->handle != 0) {
        (void)mtp_delete_file(f->handle);
        f->handle = 0;
    }
    uint32_t handle = 0;
    if (mtp_send_begin(MTP_ROOT_PARENT, f->name, (uint32_t)f->size,
            &handle) != 0) {
        slog("mtpfsd: send_begin %s size=%u failed\n", f->name,
                (unsigned)f->size);
        return -1;
    }
    uint32_t off = 0;
    while (off < (uint32_t)f->size) {
        uint32_t left = (uint32_t)f->size - off;
        uint32_t maxn = off == 0 ? (MTP_SEND_CHUNK - 12u) : MTP_SEND_CHUNK;
        uint32_t n = left > maxn ? maxn : left;
        /* Keep the final bulk transfer ending in a short packet: the phone's
         * MTP gadget only completes the data stage on a short/ZLP. */
        bool last = (off + n == (uint32_t)f->size);
        if (last && n > 1 &&
                ((off == 0 ? (n + 12u) : n) & 1023u) == 0) {
            if (mtp_send_data(f->wbuf + off, n - 1) != 0 ||
                    mtp_send_data(f->wbuf + off + n - 1, 1) != 0) {
                slog("mtpfsd: send_data tail off=%u n=%u failed\n", off, n);
                return -1;
            }
        }
        else if (mtp_send_data(f->wbuf + off, n) != 0) {
            slog("mtpfsd: send_data off=%u n=%u failed\n", off, n);
            return -1;
        }
        off += n;
    }
    uint32_t done_handle = 0;
    if (mtp_send_end(&done_handle) != 0) {
        slog("mtpfsd: send_end failed\n");
        return -1;
    }
    f->handle = done_handle ? done_handle : handle;
    f->dirty = false;
    free(f->wbuf);
    f->wbuf = NULL;
    f->wcap = 0;
    return 0;
}

static int mtpfs_mount(vdevice_t* dev, fsinfo_t* info, void* p) {
    (void)dev;
    (void)p;
    if (mtp_get_info() != 0) {
        slog("mtpfsd: not ready\n");
        return -1;
    }
    slog("mtpfsd: storage=%08x max=%llu free=%llu\n",
            _info.storage_id, (unsigned long long)_info.max_capacity,
            (unsigned long long)_info.free_space);
    info->data = 0;
    uint32_t handles[MTP_MAX_HANDLES];
    int n = 0;
    if (mtp_list_handles(MTP_ROOT_PARENT, handles, MTP_MAX_HANDLES, &n) == 0) {
        int loaded = 0;
        for (int i = 0; i < n; ++i) {
            mtp_objinfo_t oi;
            if (mtp_get_objinfo(handles[i], &oi) != 0)
                continue;
            if (oi.format == 0x3001 || oi.name[0] == 0)
                continue;
            mtp_file_t* f = (mtp_file_t*)malloc(sizeof(mtp_file_t));
            if (f == NULL)
                break;
            memset(f, 0, sizeof(*f));
            snprintf(f->name, sizeof(f->name), "%s", oi.name);
            f->handle = oi.handle;
            f->size = oi.size;
            f->next = _files;
            _files = f;
            loaded++;
        }
        slog("mtpfsd: root handles=%d files=%d\n", n, loaded);
    }
    return 0;
}

static int mtpfs_umount(vdevice_t* dev, ewokos_addr_t node, void* p) {
    (void)dev;
    (void)node;
    (void)p;
    while (_files != NULL) {
        mtp_file_t* n = _files->next;
        free(_files->wbuf);
        free(_files);
        _files = n;
    }
    return 0;
}

static int mtpfs_create(vdevice_t* dev, int pid, fsinfo_t* info_to,
        fsinfo_t* info, void* p) {
    (void)dev;
    (void)pid;
    (void)info_to;
    (void)p;
    if (!FS_IS_TYPE(info->type, FS_TYPE_FILE))
        return -1;
    mtp_file_t* existing = find_file(info->name);
    if (existing != NULL) {
        fill_file_info(info, existing);
        return 0;
    }
    mtp_file_t* f = (mtp_file_t*)malloc(sizeof(mtp_file_t));
    if (f == NULL)
        return -1;
    memset(f, 0, sizeof(*f));
    strncpy(f->name, info->name, MTP_MAX_NAME - 1);
    f->handle = 0;
    f->size = 0;
    f->dirty = true;
    f->next = _files;
    _files = f;
    info->data = (ewokos_addr_t)f;
    info->stat.size = 0;
    info->stat.mode = 0777 | 0x8000;
    info->stat.links_count = 1;
    return 0;
}

static int mtpfs_open(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        int oflag, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)p;
    mtp_file_t* f = node_of(info);
    if (f == NULL)
        return 0;
    if ((oflag & O_TRUNC) != 0 && !f->dirty) {
        if (f->handle != 0) {
            (void)mtp_delete_file(f->handle);
            f->handle = 0;
        }
        free(f->wbuf);
        f->wbuf = NULL;
        f->wcap = 0;
        f->size = 0;
        f->dirty = true;
        info->stat.size = 0;
    }
    return 0;
}

static int mtpfs_get(vdevice_t* dev, int from_pid, const char* fname,
        fsinfo_t* info, void* p) {
    (void)dev;
    (void)from_pid;
    (void)p;
    if (strcmp(fname, "/") == 0 || fname[0] == 0) {
        memset(info, 0, sizeof(fsinfo_t));
        info->type = FS_TYPE_DIR;
        info->stat.mode = 0777 | 0x4000;
        info->stat.links_count = 2;
        return 0;
    }
    mtp_file_t* f = find_file(fname);
    if (f == NULL)
        return -1;
    fill_file_info(info, f);
    return 0;
}

static fsinfo_t* mtpfs_kids(vdevice_t* dev, fsinfo_t* info_dir,
        uint32_t* num, void* p) {
    (void)dev;
    (void)p;
    *num = 0;
    if (!FS_IS_TYPE(info_dir->type, FS_TYPE_DIR))
        return NULL;
    uint32_t count = 0;
    for (mtp_file_t* f = _files; f != NULL; f = f->next)
        count++;
    fsinfo_t* kids = (fsinfo_t*)malloc(sizeof(fsinfo_t) * (count ? count : 1));
    if (kids == NULL)
        return NULL;
    uint32_t i = 0;
    for (mtp_file_t* f = _files; f != NULL; f = f->next)
        fill_file_info(&kids[i++], f);
    *num = i;
    return kids;
}

static int mtpfs_read(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        void* buf, int size, off_t offset, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)p;
    mtp_file_t* f = node_of(info);
    if (f == NULL || offset < 0)
        return -1;
    if ((uint64_t)offset >= f->size)
        return 0;
    uint64_t left = f->size - (uint64_t)offset;
    if ((uint64_t)size > left)
        size = (int)left;
    if (f->dirty || f->handle == 0) {
        if (f->wbuf == NULL)
            return 0;
        memcpy(buf, f->wbuf + offset, (size_t)size);
        return size;
    }
    if (size > (1024 * 1024))
        size = 1024 * 1024;
    int got = 0;
    if (mtp_read_file(f->handle, (uint32_t)offset, buf, (uint32_t)size,
            &got) != 0)
        return -1;
    return got;
}

static int mtpfs_write(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        const void* buf, int size, off_t offset, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)p;
    mtp_file_t* f = node_of(info);
    if (f == NULL || offset < 0 || size < 0)
        return -1;
    if (size == 0)
        return 0;
    size_t need = (size_t)offset + (size_t)size;
    if (need > f->wcap) {
        size_t cap = f->wcap ? f->wcap : 256 * 1024;
        while (cap < need)
            cap <<= 1;
        uint8_t* nb = (uint8_t*)realloc(f->wbuf, cap);
        if (nb == NULL)
            return -1;
        f->wbuf = nb;
        f->wcap = cap;
    }
    memcpy(f->wbuf + offset, buf, (size_t)size);
    uint64_t end = (uint64_t)offset + (uint64_t)size;
    if (end > f->size)
        f->size = end;
    f->dirty = true;
    info->stat.size = (off_t)f->size;
    return size;
}

static int mtpfs_close(vdevice_t* dev, int fd, int from_pid, ewokos_addr_t node,
        fsinfo_t* info, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)node;
    (void)p;
    mtp_file_t* f = node_of(info);
    if (f != NULL && f->dirty)
        return mtp_file_flush(f);
    return 0;
}

static int mtpfs_flush(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)p;
    mtp_file_t* f = node_of(info);
    if (f != NULL && f->dirty)
        return mtp_file_flush(f);
    return 0;
}

static int mtpfs_unlink(vdevice_t* dev, fsinfo_t* info, const char* fname,
        void* p) {
    (void)dev;
    (void)p;
    mtp_file_t* f = node_of(info);
    if (f == NULL)
        f = find_file(fname);
    if (f == NULL)
        return -1;
    if (f->handle != 0)
        (void)mtp_delete_file(f->handle);
    mtp_file_t** pp = &_files;
    while (*pp != NULL && *pp != f)
        pp = &(*pp)->next;
    if (*pp == f)
        *pp = f->next;
    free(f->wbuf);
    free(f);
    return vfs_del_node(info->node);
}

int main(int argc, char** argv) {
    const char* mnt_point = argc > 1 ? argv[1] : "/mnt/phone0";
    fsinfo_t dev_info;
    if (vfs_get_by_name("/dev/usb0", &dev_info) != 0) {
        slog("mtpfsd: /dev/usb0 not found\n");
        return -1;
    }
    _usb_pid = dev_info.mount_pid;

    vdevice_t dev;
    memset(&dev, 0, sizeof(vdevice_t));
    strcpy(dev.desc, "mtpfs");
    dev.mount = mtpfs_mount;
    dev.umount = mtpfs_umount;
    dev.create = mtpfs_create;
    dev.open = mtpfs_open;
    dev.get = mtpfs_get;
    dev.kids = mtpfs_kids;
    dev.read = mtpfs_read;
    dev.write = mtpfs_write;
    dev.close = mtpfs_close;
    dev.flush = mtpfs_flush;
    dev.unlink = mtpfs_unlink;
    return device_run(&dev, mnt_point, FS_TYPE_DIR, 0777, false);
}
