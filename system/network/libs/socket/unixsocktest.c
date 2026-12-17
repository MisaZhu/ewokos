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

int main(void) {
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
