#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <ewoksys/vfs.h>
#include <ewoksys/ipc_serv.h>
#include <ewoksys/klog.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/charbuf.h>

static int log_read(vdevice_t* dev,
        int fd,
        int from_pid,
        fsinfo_t* info,
        void* buf,
        int size,
        off_t offset,
        void* p) {

    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)info;
    (void)offset;
    (void)p;

    uint8_t *data = (uint8_t *)buf;
    charbuf_t* buffer = (charbuf_t*)p;
    if(size <= 0 || buffer == NULL || buffer->buffer == NULL ||
            buffer->size == 0)
        return 0;
    uint32_t n = buffer->size;
    if(n > (uint32_t)size)
        n = (uint32_t)size;
    uint32_t first = buffer->buf_size - buffer->start;
    if(first > n)
        first = n;
    memcpy(data, buffer->buffer + buffer->start, first);
    if(n > first)
        memcpy(data + first, buffer->buffer, n - first);
    uint32_t start = buffer->start + n;
    if(start >= buffer->buf_size)
        start -= buffer->buf_size;
    buffer->start = start;
    buffer->size -= n;

    /* Once the buffered log content is drained, report EOF (0) so the read
     * finishes normally like a regular file, instead of returning
     * VFS_ERR_RETRY which makes the reader block waiting for more logs. */
    return (int)n;
}

static bool _log_kmsg = false;

/*
 * Append raw bytes to the log ring buffer and wake any reader blocked on the
 * node. Shared by the file write() path and the CTRL_WRITE dev_cntl path so
 * both feed exactly the same buffer. Returns the number of bytes accepted.
 */
static int log_push(vdevice_t* dev, charbuf_t* buffer, const uint8_t* data, int size) {
    if(size <= 0 || buffer == NULL || buffer->buffer == NULL ||
            buffer->buf_size == 0 || data == NULL)
        return 0;
    int was_empty = (buffer->size == 0);
    uint32_t cap = buffer->buf_size;
    uint32_t len = buffer->size;
    uint32_t n = (uint32_t)size;
    uint64_t total = (uint64_t)len + (uint64_t)n;
    uint32_t shift = total > cap ? (uint32_t)(total - cap) : 0;
    uint32_t j0 = shift > len ? shift - len : 0;
    uint32_t w = n - j0;
    uint32_t pos = (uint32_t)(((uint64_t)buffer->start + len + j0) % cap);
    uint32_t first = cap - pos;
    if(first > w)
        first = w;
    memcpy(buffer->buffer + pos, data + j0, first);
    if(w > first)
        memcpy(buffer->buffer, data + j0 + first, w - first);
    buffer->start = (uint32_t)(((uint64_t)buffer->start + shift) % cap);
    buffer->size = total > cap ? cap : (uint32_t)total;
    /* Only the empty->non-empty edge needs to wake a reader; repeated pushes
       while the ring already has data would each cost a vfsd IPC. */
    if(was_empty)
        vfs_wakeup(dev->mnt_info.node, VFS_EVT_RD);
    return size;
}

static int log_write(vdevice_t* dev,
        int fd,
        int from_pid,
        fsinfo_t* info,
        const void* buf,
        int size,
        off_t offset,
        void* p) {

    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)info;
    (void)buf;
    (void)offset;
    (void)p;

    charbuf_t* buffer = (charbuf_t*)p;
    uint8_t *data = (uint8_t *)buf;

    if(_log_kmsg) {
        data[size] = '\0';
        kout(data, size);
    }

    return log_push(dev, buffer, data, size);
}

/*
 * Direct-write control path: a client (e.g. core forwarding a proc core-dump
 * event) hands logd a ready-made string without opening /dev/log as a file.
 */
static int log_dev_cntl(vdevice_t* dev, int from_pid, int cmd, proto_t* in, proto_t* ret, void* p) {
    (void)from_pid;
    (void)ret;

    if(cmd != CTRL_WRITE)
        return -1;

    charbuf_t* buffer = (charbuf_t*)p;
    const char* str = proto_read_str(in);
    if(str == NULL)
        return -1;

    int size = strlen(str);
    if(_log_kmsg && size > 0)
        kout(str, size);

    log_push(dev, buffer, (const uint8_t*)str, size);
    return 0;
}

#define LOG_SIZE_DEFAULT (1024*64)
static uint32_t _log_size = LOG_SIZE_DEFAULT;
static int doargs(int argc, char* argv[]) {
    int c = 0;
    while (c != -1) {
        c = getopt (argc, argv, "b:k");
        if(c == -1)
            break;

        switch (c) {
        case 'b':
            _log_size = atoi(optarg);
            break;
        case 'k':
            _log_kmsg = true;
        default:
            c = -1;
            break;
        }
    }
    return optind;
}

int main(int argc, char** argv) {
    const char* mnt_point = "/dev/log";
    int argind = doargs(argc, argv);
    if(argind < argc)
        mnt_point = argv[argind];

    if(_log_size < LOG_SIZE_DEFAULT)
        _log_size = LOG_SIZE_DEFAULT;

    charbuf_t* _buffer = charbuf_new(_log_size);
    if(_buffer == NULL)
        return -1;

    if(ipc_serv_reg(IPC_SERV_LOG) != 0) {
        slog("reg log ipc_serv error!\n");
        return -1;
    }

    vdevice_t dev;
    memset(&dev, 0, sizeof(vdevice_t));
    strcpy(dev.desc, "slog");
    dev.read = log_read;
    dev.write = log_write;
    dev.dev_cntl = log_dev_cntl;
    dev.extra_data = _buffer;

    device_run(&dev, mnt_point, FS_TYPE_CHAR, 0666, false);

    charbuf_free(_buffer);
    return 0;
}
