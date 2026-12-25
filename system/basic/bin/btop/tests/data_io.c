/* Private QEMU guest only. The default probe stays on loopback;
 * "http" uses test_wayland_http.py's fixed, restricted guestfwd endpoint.
 * Link data.c and -lsocket before the normal EwokOS libc group. */
#include "../btop.h"
#include <ewoksys/klog.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>

int main(int argc, char **argv) {
    int http = argc == 2 && !strcmp(argv[1], "http");
    static char src[4096], dst[4096];
    bt_sample s = {0};
    char path[512];
    const char *home = getenv("HOME");
    int fd = -1, sock = -1, server = -1, peer = -1, created = 0, ok = 0, line = 0;
#define CHECK(test) do { if (!(test)) { line = __LINE__; goto done; } } while (0)
    CHECK(home && home[0] == '/' && strlen(home) < sizeof path - 32);
    snprintf(path, sizeof path, "%s/.btop-test-XXXXXX", home);
    CHECK(!bt_collect(&s));
    bt_free(&s);
    fd = mkstemp(path);
    CHECK(fd >= 0);
    created = 1;
    for (unsigned i = 0; i < sizeof src; ++i) src[i] = (char)(i*17);
    CHECK(write(fd, src, sizeof src) == sizeof src);
    CHECK(lseek(fd, 0, SEEK_SET) == 0);
    CHECK(read(fd, dst, sizeof dst) == sizeof dst);
    CHECK(!memcmp(src, dst, sizeof src));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    if (http) {
        addr.sin_port = htons(80);
        addr.sin_addr.s_un.s_addr = htonl(0x0a000264u); /* 10.0.2.100 */
    } else {
        unsigned port = 30000 + getpid();
        addr.sin_port = htons(port);
        addr.sin_addr.s_un.s_addr = htonl(INADDR_LOOPBACK);
        server = socket(AF_INET, SOCK_STREAM, 0);
        CHECK(server >= 0);
        CHECK(!bind(server, (struct sockaddr *)&addr, sizeof addr));
        CHECK(!listen(server, 1));
    }
    sock = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(sock >= 0);
    CHECK(!connect(sock, (struct sockaddr *)&addr, sizeof addr));
    if (!http) {
        uint32_t len = sizeof addr;
        peer = accept(server, (struct sockaddr *)&addr, &len);
        CHECK(peer >= 0);
    }
    int reader = http ? sock : peer;
    struct timeval timeout = {.tv_sec = 3};
    CHECK(!setsockopt(reader, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout));
    memset(dst, 0, sizeof dst);
    static const char get[] = "GET /a HTTP/1.1\r\nHost: 10.0.2.100\r\nConnection: close\r\n\r\n";
    const char *msg = http ? get : src;
    unsigned size = http ? sizeof get - 1 : sizeof src;
    unsigned sent = 0, got = 0;
    while (sent < size) {
        int n = send(sock, msg + sent, size - sent, 0);
        CHECK(n > 0);
        sent += n;
    }
    unsigned cap = http ? sizeof dst - 1 : sizeof dst;
    while (got < cap) {
        int n = recv(reader, dst + got, cap - got, 0);
        CHECK(n > 0);
        got += n;
        if (http && strstr(dst, "<a href='/b'>Follow link</a>")) break;
    }
    if (http) {
        CHECK(!strncmp(dst, "HTTP/1.1 200 OK", 15));
        CHECK(strstr(dst, "<a href='/b'>Follow link</a>"));
    } else CHECK(!memcmp(src, dst, sizeof src));
    usleep(100000);
    CHECK(!bt_collect(&s));
    CHECK(s.disk_ok && s.rd && s.wr);
    CHECK(s.net_ok && s.rx && s.tx);
    ok = 1;
done:
    if (peer >= 0 && close(peer)) ok = 0;
    if (sock >= 0 && close(sock)) ok = 0;
    if (server >= 0 && close(server)) ok = 0;
    if (fd >= 0 && close(fd)) ok = 0;
    if (created && unlink(path)) ok = 0;
    klog("BTOP_IO_%s rd=%u wr=%u net_ok=%d line=%d rx=%u tx=%u mode=%s\n", ok ? "PASS" : "FAIL",
         (unsigned)s.rd, (unsigned)s.wr, s.net_ok, line, (unsigned)s.rx, (unsigned)s.tx,
         http ? "http" : "loopback");
    bt_free(&s);
    return !ok;
}
