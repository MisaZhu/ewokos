#include <ewoksys/vfs.h>
#include <errno.h>
#include <ewoksys/posix_ipc.h>
#include <poll.h>
#include <ewoksys/ipc_router.h>
#include <ewoksys/cap.h>
#include <ewoksys/ipc_buffer.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/devcmd.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <sys/wait.h>

#define CHECK(e) do { if(!(e)) { printf("routecheck: FAIL %d %s\n", __LINE__, #e); return 1; } } while(0)
#define SIZE 32768
static char gate[IPC_NAME_MAX];

static int client(int parent) {
    ipc_service_t s = {0};
    CHECK(ipc_resolve(parent, &s) == 0);
    ipc_conn_t c = s.conn, control;
    CHECK(ipc_resolve(parent, &s) == 0 && s.conn == c && s.uuid);
    CHECK(ipc_connect(gate, &control) == 0);
    CHECK(ipc_send_scalar(c, 0, 0, 0, 0, 0) == IPC_MSG_DENIED);
    ipc_packet_t expired = {0};
    CHECK(kernel_tic(NULL, &expired.deadline) == 0);
    CHECK(ipc_packet_submit(c, &expired) == IPC_MSG_TIMEOUT);
    ipc_packet_t a = {.length = IPC_INLINE_MAX + 1}, b = {0};
    CHECK(ipc_packet_submit(c, &a) == IPC_MSG_INVALID);
    a.length = 4;
    memcpy(a.data, "one", 4);
    CHECK(ipc_packet_submit(c, &a) == 0);
    a.data[0] = 0;
    b.data[5] = 0xac;
    CHECK(ipc_packet_submit(c, &b) == 0);
    ipc_waitset_t set = {.count = 2, .tickets = {a.env.reply, b.env.reply}};
    int pipefd[2];
    CHECK(pipe(pipefd) == 0);
    ipc_source_t sources[] = {
        {.type=IPC_SOURCE_FD, .source.fd=pipefd[0], .events=POLLIN},
        {.type=IPC_SOURCE_TICKET, .source.ticket=b.env.reply, .events=POLLIN}
    };
    CHECK(ipc_wait_sources(sources, 2, 3000) == 1 && sources[1].revents == POLLIN);
    CHECK(write(pipefd[1], "x", 1) == 1);
    CHECK(ipc_wait_sources(sources, 2, 0) == 2 && sources[0].revents == POLLIN);
    close(pipefd[0]);
    close(pipefd[1]);
    CHECK(ipc_wait_any(&set) == 1);
    CHECK(ipc_packet_wait(&b) == 0 && b.result == 12 && b.length == 5);
    CHECK(!memcmp(b.data, "done", 5) && b.data[5] == 0xac);
    set.count = 1;
    CHECK(kernel_tic(NULL, &set.deadline) == 0);
    set.deadline += 10000;
    CHECK(ipc_wait_any(&set) == IPC_MSG_TIMEOUT);
    CHECK(ipc_send_scalar(control, 1, 0, 0, 0, 0) == 0);
    CHECK(ipc_packet_wait(&a) == 0 && a.result == 11);

    void* data = io_alloc(SIZE);
    ipc_buffer_t buf;
    CHECK(data && ipc_memory_query(data, SIZE, &buf) == 0);
    CHECK(ipc_memory_query(data, SIZE-1, &buf) == IPC_MSG_INVALID);
    memset(&a, 0, sizeof(a));
    a.handle = buf.handle;
    a.rights = IPC_BUFFER_RW;
    CHECK(ipc_packet_submit(c, &a) == 0);
    CHECK(kernel_tic(NULL, &set.deadline) == 0);
    set.deadline += 20000;
    set.tickets[0] = a.env.reply;
    CHECK(ipc_wait_any(&set) == IPC_MSG_TIMEOUT);
    CHECK(io_free(data) == IPC_MSG_BUSY);
    CHECK(ipc_send_scalar(control, 2, 0, 0, 0, 0) == 0);
    /* Parent confirms receipt by completing another inline call. */
    memset(&b, 0, sizeof(b));
    CHECK(ipc_packet_submit(c, &b) == 0 && ipc_packet_wait(&b) == 0);
    CHECK(ipc_cancel(a.env.reply) == IPC_MSG_BUSY);
    CHECK(ipc_send_scalar(control, 3, 0, 0, 0, 0) == 0);
    CHECK(ipc_packet_wait(&a) == 0 && ((char*)data)[0] == 41);
    CHECK(dev_read_block(parent, data, SIZE, 33) == SIZE);
    CHECK(((char*)data)[SIZE-1] == 77);
    CHECK(dev_write_block(parent, data, SIZE, 34) == SIZE);
    CHECK(io_free(data) == 0);
    data = io_alloc(SIZE);
    CHECK(data && !((char*)data)[SIZE-1]);
    CHECK(ipc_memory_query(data, SIZE, &buf) == 0);
    memset(&a, 0, sizeof(a));
    a.handle = buf.handle;
    a.rights = IPC_BUFFER_RW;
    CHECK(ipc_packet_submit(c, &a) == 0);
    memset(&b, 0, sizeof(b));
    CHECK(ipc_packet_submit(c, &b) == 0 && ipc_packet_wait(&b) == 0);
    return 0; /* leave the last loan with the receiver */
}

static int packets(void) {
    ipc_endpoint_t ep, barrier;
    CHECK(ipc_endpoint_create(4, &ep) == 0 && ipc_advertise(ep, IPC_IO_BLOCK | IPC_IO_BLOCK_WRITE | IPC_IO_BORROW) == 0);
    CHECK(ipc_endpoint_create(2, &barrier) == 0 && ipc_publish(barrier, gate) == 0);
    int parent = getpid();
    int child = fork();
    CHECK(child >= 0);
    if(!child)
        exit(client(parent));
    ipc_waitset_t set = {.count = 1, .endpoints = {ep}};
    CHECK(ipc_wait_any(&set) == 0);
    ipc_packet_t a = {.data={[4]=0xbe}}, b;
    ipc_envelope_t signal;
    CHECK(ipc_packet_receive(ep, &a) == 0 && a.length == 4 && !memcmp(a.data, "one", 4));
    CHECK(a.data[4] == 0xbe);
    CHECK(ipc_packet_receive(ep, &b) == 0);
    b.result = 12;
    b.length = 5;
    memcpy(b.data, "done", 5);
    CHECK(ipc_packet_reply(&b) == 0);
    CHECK(ipc_receive(barrier, &signal) == 0);
    a.result = 11;
    ipc_reply_t old = a.env.reply;
    CHECK(ipc_packet_reply_receive(0, &a) == IPC_MSG_CLOSED && a.env.reply == old);
    CHECK(!ipc_packet_reply_receive(ep, &a) && a.env.reply && a.env.reply != old);
    ipc_borrow_view_t v;
    CHECK(ipc_borrow_view(&a.env, &v) == 0);
    ipc_packet_t duplicate = {.env.reply=old};
    CHECK(ipc_packet_reply(&duplicate) == IPC_MSG_CLOSED);
    CHECK(ipc_receive(barrier, &signal) == 0);
    CHECK(ipc_packet_receive(ep, &b) == 0 && ipc_packet_reply(&b) == 0);
    CHECK(ipc_receive(barrier, &signal) == 0);
    CHECK(ipc_packet_cancel_pending(a.env.reply) == 1);
    ((char*)v.addr)[0] = 41;
    CHECK(ipc_packet_reply(&a) == 0);
    CHECK(ipc_packet_receive(ep, &a) == 0 && ipc_borrow_view(&a.env, &v) == 0);
    ipc_io_header_t h;
    memcpy(&h, a.data, sizeof(h));
    CHECK(a.env.msg.opcode == IPC_IO_BLOCK && h.offset == 33 && v.size == SIZE);
    ((char*)v.addr)[SIZE-1] = 77;
    a.result = SIZE;
    CHECK(ipc_packet_reply(&a) == 0);
    CHECK(ipc_packet_receive(ep, &a) == 0 && ipc_borrow_view(&a.env, &v) == 0);
    memcpy(&h, a.data, sizeof(h));
    CHECK(a.env.msg.opcode == IPC_IO_BLOCK_WRITE && h.offset == 34);
    CHECK(v.size == SIZE && v.rights == IPC_BUFFER_READ && ((char*)v.addr)[SIZE-1] == 77);
    a.result = SIZE;
    CHECK(ipc_packet_reply(&a) == 0);
    CHECK(ipc_packet_receive(ep, &a) == 0 && ipc_borrow_view(&a.env, &v) == 0);
    CHECK(ipc_packet_receive(ep, &b) == 0 && ipc_packet_reply(&b) == 0);
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(ipc_endpoint_close(ep) == 0);
    ((volatile char*)v.addr)[0] = 52;
    CHECK(ipc_packet_reply(&a) == 0);
    CHECK(ipc_endpoint_close(barrier) == 0);
    return 0;
}

static int restart(void) {
    ipc_endpoint_t ep;
    int pid = getpid();
    ipc_service_t first, next;
    CHECK(ipc_endpoint_create(1, &ep) == 0);
    CHECK(ipc_advertise(ep, IPC_IO_READ | IPC_IO_INLINE) == 0);
    CHECK(ipc_router_service(pid, 8, &first) == 0);
    CHECK(ipc_endpoint_close(ep) == 0);
    CHECK(ipc_router_service(pid, 8, &next) == IPC_MSG_CLOSED);
    CHECK(ipc_endpoint_create(1, &ep) == 0);
    CHECK(ipc_advertise(ep, IPC_IO_WRITE | IPC_IO_INLINE) == 0);
    CHECK(ipc_router_service(pid, 8, &next) == 0);
    CHECK(next.conn != first.conn && next.features == (IPC_IO_WRITE | IPC_IO_INLINE));
    ipc_packet_t stale = {0};
    CHECK(ipc_packet_submit(first.conn, &stale) == IPC_MSG_CLOSED);
    /* Close after accepting a write. The router must report the ambiguous
     * outcome without telling dev_write to submit a second time. */
    int child = fork();
    CHECK(child >= 0);
    if(!child) {
        char bytes[8] = "abc";
        ipc_io_request_t req = {.operation = IPC_IO_WRITE, .size = sizeof(bytes), .fd = 4};
        int result = 0;
        int handled = ipc_router_io(pid, 4, NULL, 0, bytes, &req, &result);
        exit(handled == 1 && result == -1 ? 0 : 1);
    }
    CHECK(ipc_packet_receive(ep, &stale) == 0);
    CHECK(stale.env.msg.opcode == IPC_IO_WRITE);
    CHECK(ipc_endpoint_close(ep) == 0);
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);

    /* The standard unprivileged test image has no CAP_EP or CAP_ROOT. */
    cap_info_t info;
    int privileged = 0;
    for(int i = 0; i < CNODE_SLOTS; i++) {
        CHECK(cap_get(i, &info) == 0);
        if(info.cap.type == CAP_ROOT || info.cap.type == CAP_EP)
            privileged = 1;
    }
    if(!privileged) {
        CHECK(ipc_endpoint_create(1, &ep) == 0);
        CHECK(ipc_advertise(ep, IPC_IO_READ | IPC_SERVICE_PRIVATE) == 0);
        CHECK(ipc_router_service(pid, 8, &next) == IPC_MSG_DENIED);
        CHECK(ipc_endpoint_close(ep) == 0);
        printf("routecheck: permissions PASS\n");
    }
    return 0;
}

/* The peer consumes a registered write and exits before replying.
 * The caller must report a terminal error, never request legacy replay. */
static int region_peer_exit(void) {
    int child = fork();
    CHECK(child >= 0);
    if(!child) {
        ipc_endpoint_t ep;
        ipc_packet_t packet;
        ipc_borrow_view_t view;
        CHECK(!ipc_endpoint_create(1, &ep));
        CHECK(!ipc_advertise(ep, IPC_SERVICE_REGION | IPC_IO_WRITE |
                IPC_IO_STAGE | IPC_IO_BORROW));
        CHECK(!ipc_packet_receive(ep, &packet));
        CHECK(packet.env.msg.opcode == IPC_IO_WRITE);
        CHECK(!ipc_borrow_view(&packet.env, &view));
        CHECK(view.rights == IPC_BUFFER_READ && view.size == SIZE);
        CHECK(((unsigned char*)view.addr)[SIZE-1] == 0xa7);
        exit(0);
    }
    ipc_service_t service;
    int rc = IPC_MSG_CLOSED;
    for(int i = 0; i < 500 && rc == IPC_MSG_CLOSED; i++) {
        usleep(10000);
        rc = ipc_router_service(child, 4, &service);
    }
    CHECK(!rc);
    void* data = malloc(SIZE);
    CHECK(data);
    memset(data, 0xa7, SIZE);
    ipc_io_request_t req = {.operation = IPC_IO_WRITE, .size = SIZE, .fd = 4};
    int saved = ipc_router_set_mode(IPC_MODE_REGION);
    int result = 0;
    ipc_router_region_stats_t before, after;
    ipc_router_region_stats(&before);
    CHECK(ipc_router_io(child, 4, NULL, 0, data, &req, &result) == 1);
    CHECK(result == -1 && errno == EIO);
    ipc_router_region_stats(&after);
    CHECK(after.submissions == before.submissions + 1);
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && WIFEXITED(status) && !WEXITSTATUS(status));
    free(data);
    ipc_router_set_mode(saved);
    printf("routecheck: region peer exit without replay PASS\n");
    return 0;
}

static int files(void) {
    int fd = open("/bin/msgtest", O_RDONLY);
    CHECK(fd >= 0);
    char magic[4], normal[1024];
    char* data = io_alloc(SIZE);
    CHECK(data != NULL);
    CHECK(read(fd, magic, 4) == 4);
    CHECK(lseek(fd, 0, SEEK_SET) == 0 && read(fd, normal, sizeof(normal)) == sizeof(normal));
    CHECK(lseek(fd, 0, SEEK_SET) == 0 && read(fd, data, SIZE) == SIZE);
    CHECK(!memcmp(data, normal, sizeof(normal)) && !memcmp(data, magic, 4));
    close(fd);
    ipc_route_stats_t stats[IPC_ROUTE_COUNT];
    ipc_router_stats(stats);
    printf("routecheck: inline=%u shm=%u borrow=%u\n", stats[IPC_ROUTE_INLINE].calls,
           stats[IPC_ROUTE_SHM].calls, stats[IPC_ROUTE_BORROW].calls);
    CHECK(stats[IPC_ROUTE_INLINE].calls && stats[IPC_ROUTE_SHM].calls && stats[IPC_ROUTE_BORROW].calls);
    /* Optional writable scratch directory on the packet-capable volume. */
    if(access("/route-scratch", W_OK) == 0) {
        char name[64];
        snprintf(name, sizeof(name), "/route-scratch/io.%d", getpid());
        fd = open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
        CHECK(fd >= 0);
        memset(data, 0x42, SIZE);
        CHECK(write(fd, data, SIZE) == SIZE);
        CHECK(write(fd, "tail", 4) == 4);
        CHECK(lseek(fd, 0, SEEK_SET) == 0);
        memset(data, 0, SIZE);
        CHECK(read(fd, data, SIZE) == SIZE);
        for(int i = 0; i < SIZE; i++)
            CHECK(data[i] == 0x42);
        CHECK(read(fd, magic, 4) == 4 && !memcmp(magic, "tail", 4));
        CHECK(read(fd, magic, 4) == 0);
        CHECK(close(fd) == 0 && unlink(name) == 0);
        ipc_router_stats(stats);
        CHECK(stats[IPC_ROUTE_BORROW].calls >= 3);
        printf("routecheck: writes PASS\n");
    }
    CHECK(io_free(data) == 0);
    return 0;
}

static int auto_reads(void) {
    CHECK(ipc_router_get_mode() == IPC_MODE_AUTO);
    ipc_router_trim_regions();
    int fd = open("/bin/msgtest", O_RDONLY);
    unsigned char* reference = malloc(SIZE);
    unsigned char* data = malloc(SIZE);
    CHECK(fd >= 0 && reference && data);
    for(unsigned i = 0; i < SIZE; i += 4096)
        CHECK(read(fd, reference+i, 4096) == 4096);

    ipc_region_stats_t base, used;
    ipc_router_region_stats_t a, b;
    ipc_route_stats_t before[IPC_ROUTE_COUNT], after[IPC_ROUTE_COUNT];
    CHECK(!ipc_region_stats(&base));
    ipc_router_region_stats(&a);
    /* Interleave one nearby size during the Region probe. The smaller
     * request starts cold and must leave the exact-size mapping warm. */
    for(unsigned i = 0; i < 33; i++) {
        int n = i == 5 ? SIZE-1 : SIZE;
        CHECK(lseek(fd, 0, SEEK_SET) == 0);
        for(unsigned j = 0; j < SIZE; j++) data[j] = ~reference[j];
        unsigned char guard = data[SIZE-1];
        ipc_router_stats(before);
        CHECK(read(fd, data, n) == n && !memcmp(data, reference, n));
        ipc_router_stats(after);
        if(i == 5) CHECK(data[SIZE-1] == guard);
        if(i == 0 || i == 5)
            CHECK(after[IPC_ROUTE_SHM].calls == before[IPC_ROUTE_SHM].calls+1);
        if(i == 6) {
            ipc_router_region_stats(&b);
            CHECK(b.registrations == a.registrations+1 && b.hits == a.hits+1);
        }
    }
    ipc_router_region_stats(&b);
    CHECK(b.registrations == a.registrations+1 && b.failures == a.failures);
    CHECK(b.submissions >= a.submissions+11 && b.submissions-a.submissions == b.hits-a.hits+1);
    CHECK(!ipc_region_stats(&used) && used.active == base.active+1 && !used.inflight);
    CHECK(used.maps == base.maps+1 && used.reuses-base.reuses == b.hits-a.hits);
    ipc_router_trim_regions();
    CHECK(!ipc_region_stats(&used) && used.active == base.active && used.bytes == base.bytes);
    CHECK(lseek(fd, 0, SEEK_SET) == 0);
    ipc_router_stats(before);
    CHECK(read(fd, data, SIZE) == SIZE && !memcmp(data, reference, SIZE));
    ipc_router_stats(after);
    CHECK(after[IPC_ROUTE_SHM].calls == before[IPC_ROUTE_SHM].calls+1);
    CHECK(!close(fd));
    free(data);
    free(reference);
    printf("routecheck: AUTO cold reuse trim PASS\n");
    return 0;
}

static int modes(void) {
    int saved = ipc_router_get_mode();
    CHECK(ipc_router_set_mode(-1) == -1 && errno == EINVAL);
    char* bytes = malloc(2*SIZE);
    CHECK(bytes);
    fsinfo_t info;
    CHECK(vfs_get_by_name("/bin", &info) == 0);
    uint32_t counts[2];
    for(int i = 0; i < 2; i++) {
        CHECK(ipc_router_set_mode(i ? IPC_MODE_PACKET : IPC_MODE_LEGACY) >= 0);
        int fd = open("/bin/msgtest", O_RDONLY);
        CHECK(fd >= 0);
        ipc_route_stats_t before[IPC_ROUTE_COUNT], after[IPC_ROUTE_COUNT];
        ipc_router_stats(before);
        CHECK(read(fd, bytes+i*SIZE, SIZE) == SIZE);
        ipc_router_stats(after);
        CHECK(after[IPC_ROUTE_BORROW].calls - before[IPC_ROUTE_BORROW].calls == (unsigned)i);
        close(fd);
        ipc_router_stats(before);
        fsinfo_t* kids = vfs_kids(&info, &counts[i]);
        CHECK(kids && counts[i]);
        free(kids);
        ipc_router_stats(after);
        CHECK(after[IPC_ROUTE_BORROW].calls - before[IPC_ROUTE_BORROW].calls == (unsigned)i);
    }
    CHECK(counts[0] == counts[1] && !memcmp(bytes, bytes+SIZE, SIZE));
    char path[64];
    snprintf(path, sizeof(path), "/tmp/router.%d", getpid());
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
    CHECK(fd >= 0);
    ipc_route_stats_t before[IPC_ROUTE_COUNT], after[IPC_ROUTE_COUNT];
    ipc_router_stats(before);
    CHECK(write(fd, bytes, SIZE) == SIZE);
    CHECK(lseek(fd, 0, SEEK_SET) == 0);
    memset(bytes+SIZE, 0, SIZE);
    CHECK(read(fd, bytes+SIZE, SIZE) == SIZE && !memcmp(bytes, bytes+SIZE, SIZE));
    ipc_router_stats(after);
    CHECK(after[IPC_ROUTE_BORROW].calls == before[IPC_ROUTE_BORROW].calls+2);
    CHECK(!close(fd) && !unlink(path));
    ipc_router_region_stats_t a, b;
    ipc_router_trim_regions();
    ipc_router_region_stats(&a);
    CHECK(ipc_router_set_mode(IPC_MODE_REGION) == IPC_MODE_PACKET);
    fd = open("/bin/msgtest", O_RDONLY);
    CHECK(fd >= 0);
    for(int i = 0; i < 3; i++) {
        if(i == 2) ipc_router_trim_regions();
        memset(bytes+SIZE, 0, SIZE);
        CHECK(lseek(fd, 0, SEEK_SET) == 0);
        CHECK(read(fd, bytes+SIZE, SIZE) == SIZE && !memcmp(bytes, bytes+SIZE, SIZE));
    }
    ipc_router_region_stats(&b);
    CHECK(b.registrations == a.registrations+2 && b.hits == a.hits+1);
    CHECK(b.submissions == a.submissions+3 && b.failures == a.failures);
    /* Break a warm connection behind the router. The stale hint cannot
     * deliver. This read may fall back and the next must register anew. */
    ipc_service_t first, next;
    CHECK(!vfs_get_by_fd(fd, &info));
    CHECK(!ipc_router_service(info.mount_pid, fd, &first));
    CHECK(!ipc_disconnect(first.conn));
    for(int i = 0; i < 2; i++) {
        memset(bytes+SIZE, 0, SIZE);
        CHECK(lseek(fd, 0, SEEK_SET) == 0);
        CHECK(read(fd, bytes+SIZE, SIZE) == SIZE && !memcmp(bytes, bytes+SIZE, SIZE));
    }
    CHECK(!ipc_router_service(info.mount_pid, fd, &next) && next.conn != first.conn);
    ipc_router_region_stats(&a);
    CHECK(a.registrations == b.registrations+1 && a.submissions > b.submissions);
    /* A short reply must not copy bytes beyond the reported length. */
    CHECK(info.stat.size > 7 && lseek(fd, info.stat.size-7, SEEK_SET) == info.stat.size-7);
    memset(bytes+SIZE, 0x5a, SIZE);
    CHECK(read(fd, bytes+SIZE, SIZE) == 7);
    for(unsigned i=7; i<SIZE; i++) CHECK(bytes[SIZE+i] == 0x5a);
    CHECK(read(fd, bytes+SIZE, SIZE) == 0);
    ipc_router_trim_regions();
    CHECK(!close(fd));
    printf("routecheck: region reuse and trim PASS\n");
    free(bytes);
    ipc_router_set_mode(saved);
    return 0;
}

int main(void) {
    setbuf(stdout, NULL);
    snprintf(gate, sizeof(gate), "route.%d", getpid());
    ipc_io_request_t q = {.operation = IPC_IO_READ, .size = 4194304, .dma = 1};
    CHECK(ipc_router_select(&q) == IPC_ROUTE_DMA);
    q.dma = 0;
    CHECK(ipc_router_select(&q) == IPC_ROUTE_SHM);
    q.size = 32;
    CHECK(ipc_router_select(&q) == IPC_ROUTE_PROTO);
    CHECK(packets() == 0);
    printf("routecheck: packets PASS\n");
    CHECK(restart() == 0);
    CHECK(files() == 0);
    CHECK(auto_reads() == 0);
    CHECK(modes() == 0);
    CHECK(!region_peer_exit());
    printf("routecheck: modes PASS\n");
    printf("routecheck: PASS\n");
    return 0;
}
