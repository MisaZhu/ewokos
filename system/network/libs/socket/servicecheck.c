/* QEMU-only loopback device. Runs the real socket library and vdevice
 * dispatch without a NIC or physical peripherals. */
#include <ewoksys/ipc_router.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>
#include <ewoksys/devcmd.h>
#include <ewoksys/posix_ipc.h>
#include <sys/socket.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>

#define CHECK(e) do { if(!(e)) { printf("servicecheck: FAIL %d errno=%d %s\n", __LINE__, errno, #e); return 1; } } while(0)
#define NODE "/dev/teststream"
static unsigned char buffer[8192];
static int used, queries;

static int put(vdevice_t* dev, int fd, int pid, fsinfo_t* info, const void* data,
               int size, off_t offset, void* p) {
    if(used || (unsigned)size > sizeof(buffer)) return -1;
    memcpy(buffer, data, size);
    return used = size;
}

static int take(vdevice_t* dev, int fd, int pid, fsinfo_t* info, void* data,
                int size, off_t offset, void* p) {
    if(!used) return VFS_ERR_RETRY;
    if(size < used) return -1;
    memcpy(data, buffer, used);
    size = used;
    used = 0;
    return size;
}

static int put_block(vdevice_t* dev, int pid, const void* data, int size, int index, void* p) {
    return index == 7 ? put(dev, -1, pid, NULL, data, size, 0, p) : -1;
}

static int take_block(vdevice_t* dev, int pid, void* data, int size, int index, void* p) {
    return index == 7 ? take(dev, -1, pid, NULL, data, size, 0, p) : -1;
}

static int query(vdevice_t* dev, int pid, int cmd, proto_t* in, proto_t* out, void* p) {
    PF->addi(out, ++queries);
    return 0;
}

static int serve(void) {
    static const int commands[] = {40};
    vdevice_t dev = {0};
    strcpy(dev.desc, "teststream");
    dev.read = take;
    dev.write = put;
    dev.dev_cntl = query;
    dev.read_block = take_block;
    dev.write_block = put_block;
    device_route_serial();
    device_route_queries(commands, 1);
    device_enable_router(IPC_SERVICE_REGION | IPC_IO_QUERY | IPC_IO_SOCKET | IPC_IO_STREAM | IPC_IO_STAGE |
                         IPC_IO_BLOCK | IPC_IO_BLOCK_WRITE | IPC_IO_INLINE | IPC_IO_BORROW | IPC_IO_READ | IPC_IO_WRITE);
    return device_run(&dev, NODE, FS_TYPE_CHAR, 0666, true);
}

int main(int argc, char** argv) {
    if(argc > 1) return serve();
    setbuf(stdout, NULL);
    int fd = open(NODE, O_RDWR);
    CHECK(fd >= 0);
    ipc_route_stats_t a[IPC_ROUTE_COUNT], b[IPC_ROUTE_COUNT];
    ipc_router_region_stats_t start, end;
    ipc_router_region_stats(&start);
    ipc_router_stats(a);
    memset(buffer, 0xab, sizeof(buffer));
    CHECK(send(fd, buffer, sizeof(buffer), 0) == sizeof(buffer));
    memset(buffer, 0, sizeof(buffer));
    CHECK(recv(fd, buffer, sizeof(buffer), 0) == sizeof(buffer));
    for(unsigned i=0; i<sizeof(buffer); i++) CHECK(buffer[i] == 0xab);
    CHECK(recv(fd, buffer, 8, MSG_DONTWAIT) == -1 && errno == EAGAIN);
    CHECK(send(fd, "xyz", 3, 0) == 3);
    CHECK(recv(fd, buffer, 8, 0) == 3 && !memcmp(buffer, "xyz", 3));
    for(int i=0; i<2; i++) {
        proto_t out;
        PF->init(&out);
        CHECK(!dev_cntl(NODE, 40+i, NULL, &out));
        CHECK(proto_read_int(&out) == i+1);
        PF->clear(&out);
    }
    ipc_router_stats(b);
    CHECK(b[IPC_ROUTE_BORROW].calls == a[IPC_ROUTE_BORROW].calls+2);
    CHECK(b[IPC_ROUTE_INLINE].calls == a[IPC_ROUTE_INLINE].calls+4);
    fsinfo_t info;
    CHECK(vfs_get_by_fd(fd, &info) == 0);
    for(int i = 0; i < 2; i++) {
        /* Same streaming interface used by sound devices. */
        memset(buffer, 0x31+i, sizeof(buffer));
        CHECK(write(fd, buffer, sizeof(buffer)) == sizeof(buffer));
        memset(buffer, 0, sizeof(buffer));
        CHECK(read(fd, buffer, sizeof(buffer)) == sizeof(buffer));
        for(unsigned j=0; j<sizeof(buffer); j++) CHECK(buffer[j] == 0x31+i);
        CHECK(dev_write_block(info.mount_pid, buffer, sizeof(buffer), 7) == sizeof(buffer));
        memset(buffer, 0, sizeof(buffer));
        CHECK(dev_read_block(info.mount_pid, buffer, sizeof(buffer), 7) == sizeof(buffer));
        for(unsigned j=0; j<sizeof(buffer); j++) CHECK(buffer[j] == 0x31+i);
    }
    ipc_router_region_stats(&end);
    CHECK(end.submissions-start.submissions == 10 && end.hits-start.hits >= 6);
    CHECK(end.failures == start.failures);
    ipc_router_trim_regions();
    printf("servicecheck: socket, stream, block regions PASS\n");
    close(fd);
    printf("servicecheck: PASS\n");
    return 0;
}
