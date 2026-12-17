#include <ewoksys/posix_ipc.h>
#include <ewoksys/ipc_router.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/select.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdio.h>

#define CHECK(e) do { if(!(e)) { printf("unixsocktest: FAIL %d errno=%d %s\n", __LINE__, errno, #e); return 1; } } while(0)

static int ring_test(void) {
    int f[2];
    static unsigned char data[24576], out[16384];
    for(unsigned i=0; i<sizeof(data); i++) data[i] = i%251;
    CHECK(!socketpair(AF_UNIX, SOCK_STREAM, 0, f));
    ipc_route_stats_t before[IPC_ROUTE_COUNT], after[IPC_ROUTE_COUNT];
    ipc_router_stats(before);
    CHECK(write(f[0], data, 12000) == 12000);
    CHECK(read(f[1], out, 8000) == 8000 && !memcmp(out, data, 8000));
    CHECK(write(f[0], data+12000, 12576) == 12384);
    CHECK(send(f[0], data, 1, MSG_DONTWAIT) < 0 && errno == EAGAIN);
    CHECK(recv(f[1], out, sizeof(out), MSG_PEEK) == sizeof(out));
    CHECK(!memcmp(out, data+8000, sizeof(out)));
    CHECK(read(f[1], out, sizeof(out)) == sizeof(out));
    CHECK(!memcmp(out, data+8000, sizeof(out)));
    ipc_router_stats(after);
    CHECK(after[IPC_ROUTE_RING].calls >= before[IPC_ROUTE_RING].calls+5);
    CHECK(write(f[0], "s", 1) == 1 && read(f[1], out, 1) == 1 && out[0] == 's');
    int child = fork(), status;
    CHECK(child >= 0);
    if(!child) {
        close(f[1]);
        exit(write(f[0], data, 8192) != 8192);
    }
    close(f[0]);
    const void* view;
    CHECK(ipc_stream_view(f[1], &view) == 8192 && !memcmp(view, data, 8192));
    CHECK(ipc_stream_consume(f[1], view, 8193) == -1 && errno == EINVAL);
    CHECK(!ipc_stream_consume(f[1], view, 2000));
    CHECK(ipc_stream_view(f[1], &view) == 6192 && !memcmp(view, data+2000, 6192));
    CHECK(!ipc_stream_consume(f[1], view, 6192));
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    close(f[1]);
    printf("unixsocktest: ring PASS\n");
    return 0;
}

static int resize_test(void) {
    static char data[32768], copy[32768];
    int f[2];
    ipc_transport_stats_t before, after;
    CHECK(!ipc_transport_stats(&before));
    CHECK(!socketpair(AF_UNIX, SOCK_STREAM, 0, f));
    unsigned lengths[] = {16384, 24576, 4096, 4096, 4096, 4096};
    for(unsigned i=0; i<sizeof(lengths)/sizeof(lengths[0]); i++) {
        unsigned n = lengths[i];
        memset(data, i+1, n);
        CHECK(write(f[0], data, n) == n);
        CHECK(read(f[1], copy, n) == n && !memcmp(copy, data, n));
    }
    close(f[0]);
    close(f[1]);
    CHECK(!ipc_transport_stats(&after));
    CHECK(after.grows > before.grows && after.shrinks > before.shrinks);
    CHECK(after.live_bytes == before.live_bytes && !after.audit_errors);
    printf("unixsocktest: resize PASS\n");
    return 0;
}

int main(void) {
    CHECK(!ring_test());
    CHECK(!resize_test());
    int f[2], status;
    char b[16];
    CHECK(!socketpair(AF_UNIX, SOCK_STREAM, 0, f));
    int alt = dup(f[0]);
    CHECK(alt >= 0);
    close(f[0]);
    CHECK(recv(alt, b, 1, MSG_DONTWAIT) < 0 && errno == EAGAIN);
    CHECK(!fcntl(alt, F_SETFL, O_NONBLOCK));
    CHECK(read(alt, b, 1) < 0 && errno == EAGAIN);
    CHECK(!fcntl(alt, F_SETFL, 0));
    int child = fork();
    CHECK(child >= 0);
    if(!child) {
        close(alt);
        usleep(10000);
        CHECK(write(f[1], "hi", 2) == 2);
        CHECK(!shutdown(f[1], SHUT_WR));
        CHECK(read(f[1], b, 1) == 1 && b[0] == '!');
        close(f[1]);
        exit(0);
    }
    close(f[1]);
    struct pollfd p = {.fd=alt, .events=POLLIN};
    CHECK(poll(&p, 1, 2000) == 1 && (p.revents & POLLIN));
    CHECK(recv(alt, b, 2, MSG_PEEK) == 2 && !memcmp(b, "hi", 2));
    fd_set set;
    FD_ZERO(&set);
    FD_SET(alt, &set);
    struct timeval tv = {0};
    CHECK(select(alt+1, &set, NULL, NULL, &tv) == 1 && FD_ISSET(alt, &set));
    CHECK(read(alt, b, 2) == 2 && read(alt, b, 1) == 0);
    CHECK(write(alt, "!", 1) == 1);
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(write(alt, "!", 1) < 0 && errno == EPIPE);
    close(alt);
    CHECK(!socketpair(AF_UNIX, SOCK_DGRAM, 0, f));
    struct iovec vec[] = {{"one", 3}, {"two", 3}};
    struct msghdr msg = {.msg_iov=vec, .msg_iovlen=2};
    CHECK(sendmsg(f[0], &msg, 0) == 6);
    vec[0] = (struct iovec){b, 2};
    vec[1] = (struct iovec){b+2, 2};
    CHECK(recvmsg(f[1], &msg, 0) == 4 && (msg.msg_flags & MSG_TRUNC) && !memcmp(b, "onet", 4));
    CHECK(recv(f[1], b, 1, MSG_DONTWAIT) < 0 && errno == EAGAIN);
    close(f[0]);
    close(f[1]);
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    int c = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr = {.sun_family=AF_UNIX, .sun_path="/test/socket"};
    CHECK(s >= 0 && c >= 0);
    CHECK(!bind(s, (struct sockaddr*)&addr, sizeof(addr)));
    CHECK(!listen(s, 2));
    CHECK(!connect(c, (struct sockaddr*)&addr, sizeof(addr)));
    int a = accept(s, NULL, NULL);
    CHECK(a >= 0);
    socklen_t len = sizeof(addr);
    addr.sun_path[0] = 0;
    CHECK(!getpeername(c, (struct sockaddr*)&addr, &len) && !strcmp(addr.sun_path, "/test/socket"));
    close(s);
    CHECK(send(c, "ok", 2, 0) == 2 && recv(a, b, 2, 0) == 2 && !memcmp(b, "ok", 2));
    close(c);
    close(a);
    printf("unixsocktest: PASS\n");
    return 0;
}
