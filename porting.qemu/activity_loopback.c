// Guest-only TCP fixture for test_activity_loopback.py.
#include <ewoksys/activity.h>
#include <ewoksys/proc.h>
#include <ewoksys/vdevice.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define CHECK(test) do { if (!(test)) { printf("ACTIVITY_FAIL line=%d\n", __LINE__); return 1; } } while (0)

static int snapshot(activity_io_t *total, activity_io_t *me) {
    proto_t out;
    PF->init(&out);
    int pid = getpid();
    uint32_t uuid = proc_get_uuid(pid);
    int size = 0;
    CHECK(dev_cntl("/dev/net0", ACTIVITY_CMD_IO, NULL, &out) == 0);
    const unsigned char *data = proto_read(&out, &size);
    CHECK(data && size >= (int)sizeof(*total) && size % sizeof(*total) == 0);
    memcpy(total, data, sizeof(*total));
    CHECK(total->pid == -1);
    memset(me, 0, sizeof(*me));
    for (int i = 1; i < size / (int)sizeof(*me); i++) {
        activity_io_t row;
        memcpy(&row, data + i*sizeof(row), sizeof(row));
        if (row.pid == pid && row.uuid == uuid) *me = row;
    }
    PF->clear(&out);
    return 0;
}

static int transfer(int fd, int sending, int n) {
    unsigned char msg[37];
    memset(msg, sending ? 0x5a : 0, sizeof(msg));
    int offset = 0;
    while (offset < n) {
        int done = sending ? send(fd, msg+offset, n-offset, 0) : recv(fd, msg+offset, n-offset, 0);
        CHECK(done > 0);
        offset += done;
    }
    for (int i = 0; i < n; i++) CHECK(msg[i] == 0x5a);
    return 0;
}

int main(int argc, char **argv) {
    int tty = open("/dev/tty0", O_RDWR);
    if (tty < 0) return 1;
    dup2(tty, 1);
    if (tty != 1) close(tty);
    setbuf(stdout, NULL);
    int client = argc > 1 && !strcmp(argv[1], "client");
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(9876);
    addr.sin_addr.s_un.s_addr = htonl(INADDR_LOOPBACK);
    int s = socket(AF_INET, SOCK_STREAM, 0), fd = s;
    CHECK(s >= 0);
    activity_io_t base, total, me;
    CHECK(!snapshot(&base, &me));
    CHECK(!me.bytesIn && !me.bytesOut);
    if (client) {
        CHECK(!connect(s, (struct sockaddr *)&addr, sizeof(addr)));
        CHECK(!transfer(fd, 1, 37));
        CHECK(!transfer(fd, 0, 19));
    } else {
        CHECK(!bind(s, (struct sockaddr *)&addr, sizeof(addr)));
        CHECK(!listen(s, 1));
        printf("ACTIVITY_LISTEN\n");
        uint32_t len = sizeof(addr);
        fd = accept(s, (struct sockaddr *)&addr, &len);
        CHECK(fd >= 0);
        CHECK(!transfer(fd, 0, 37));
        CHECK(!transfer(fd, 1, 19));
    }
    for (int i = 0; i < 100; i++) {
        CHECK(!snapshot(&total, &me));
        if (total.bytesIn - base.bytesIn >= 56) break;
        usleep(10000);
    }
    printf("ACTIVITY_%s pid=%d uuid=%u rx=%u tx=%u total_rx=%u total_tx=%u\n",
           client ? "CLIENT" : "SERVER", me.pid, me.uuid, (unsigned)me.bytesIn,
           (unsigned)me.bytesOut, (unsigned)(total.bytesIn-base.bytesIn),
           (unsigned)(total.bytesOut-base.bytesOut));
    CHECK(me.uuid && me.bytesIn == (client ? 19 : 37) && me.bytesOut == (client ? 37 : 19));
    CHECK(total.bytesIn-base.bytesIn == 56 && total.bytesOut-base.bytesOut == 56);
    close(fd);
    if (!client) close(s);
    printf("ACTIVITY_PASS_%s\n", client ? "CLIENT" : "SERVER");
    return 0;
}
