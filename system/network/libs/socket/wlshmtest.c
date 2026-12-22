/* Cross-process SCM_RIGHTS test. Create the memfd after fork so that the
 * receiver cannot accidentally use an inherited descriptor or mapping. */
#include <ewoksys/posix_ipc.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define CHECK(e) do { if (!(e)) { printf("wlshmtest: FAIL %d errno=%d %s\n", \
        __LINE__, errno, #e); fflush(stdout); return 1; } } while (0)

enum { SIZE = 65536 };
typedef union {
    struct cmsghdr align;
    unsigned char bytes[CMSG_SPACE(sizeof(int))];
} control_t;

static int send_payload(int sock, int fd, void *data, unsigned length) {
    control_t ctl = {0};
    struct iovec vec = { data, length };
    struct msghdr msg = { .msg_iov=&vec, .msg_iovlen=1,
        .msg_control=ctl.bytes, .msg_controllen=sizeof(ctl.bytes) };
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
    if (!c) return -1;
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof(fd));
    memcpy(CMSG_DATA(c), &fd, sizeof(fd));
    return sendmsg(sock, &msg, 0);
}

static int send_fd(int sock, int fd) {
    return send_payload(sock, fd, "F", 1);
}

/* A successful short send consumes the control data. Retry only the tail,
 * and keep offering control space on every read to detect duplicate FDs. */
static int short_send(int s[2], int fd) {
    static unsigned char payload[16384+129], block[4096];
    for (unsigned i = 0; i < sizeof(payload); i++) payload[i] = i % 251;
    int sent = send_payload(s[0], fd, payload, sizeof(payload));
    CHECK(sent == 16384);
    unsigned pos = 0;
    while (pos < sizeof(payload)) {
        if (pos == (unsigned)sent) {
            unsigned tail = sizeof(payload) - pos;
            CHECK(write(s[0], payload + pos, tail) == (int)tail);
        }
        control_t ctl = {0};
        struct iovec vec = { block, sizeof(block) };
        struct msghdr msg = { .msg_iov=&vec, .msg_iovlen=1,
            .msg_control=ctl.bytes, .msg_controllen=sizeof(ctl.bytes) };
        int got = recvmsg(s[1], &msg, MSG_DONTWAIT);
        CHECK(got > 0 && (unsigned)got <= sizeof(payload) - pos);
        CHECK(!memcmp(block, payload + pos, got) && !(msg.msg_flags & MSG_CTRUNC));
        if (pos == 0) {
            struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
            CHECK(c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS);
            CHECK(c->cmsg_len == CMSG_LEN(sizeof(int)) && !CMSG_NXTHDR(&msg, c));
            int received;
            memcpy(&received, CMSG_DATA(c), sizeof(received));
            CHECK(close(received) == 0);
        } else CHECK(msg.msg_controllen == 0);
        pos += got;
    }
    return 0;
}

/* Distinguish queued descriptions by their lengths. Read with a buffer large
 * enough to cross both control boundaries if the stream bookkeeping fails. */
static int check_record(int sock, char tag, unsigned size, unsigned capacity) {
    char data[8];
    control_t ctl = {0};
    struct iovec vec = { data, sizeof(data) };
    struct msghdr msg = { .msg_iov=&vec, .msg_iovlen=1,
        .msg_control=ctl.bytes, .msg_controllen=capacity };
    CHECK(recvmsg(sock, &msg, 0) == 1 && data[0] == tag);
    if (!size) {
        CHECK(msg.msg_controllen == 0);
        CHECK(!!(msg.msg_flags & MSG_CTRUNC) == (tag == 'F'));
        return 0;
    }
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
    CHECK(c && c->cmsg_len == CMSG_LEN(sizeof(int)) && !(msg.msg_flags & MSG_CTRUNC));
    int fd;
    memcpy(&fd, CMSG_DATA(c), sizeof(fd));
    struct stat st;
    CHECK(fstat(fd, &st) == 0 && st.st_size == size);
    CHECK(close(fd) == 0);
    return 0;
}

static int queue_test(void) {
    ipc_transport_stats_t before, after;
    CHECK(ipc_transport_stats(&before) == 0);
    int s[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0);
    CHECK(send_fd(s[0], s[1]) < 0);
    int a = memfd_create("a", 0), b = memfd_create("b", 0);
    CHECK(a >= 0 && b >= 0);
    CHECK(ftruncate(a, SIZE) == 0 && ftruncate(b, 2 * SIZE) == 0);
    CHECK(!short_send(s, a));
    CHECK(write(s[0], "p", 1) == 1);
    CHECK(send_fd(s[0], a) == 1 && send_fd(s[0], b) == 1);
    unsigned full = CMSG_SPACE(sizeof(int));
    CHECK(!check_record(s[1], 'p', 0, full));
    CHECK(!check_record(s[1], 'F', SIZE, full));
    CHECK(!check_record(s[1], 'F', 2 * SIZE, full));

    CHECK(send_fd(s[0], a) == 1);
    CHECK(!check_record(s[1], 'F', 0, CMSG_LEN(0)));
    CHECK(send_fd(s[0], b) == 1);
    char tag;
    CHECK(read(s[1], &tag, 1) == 1 && tag == 'F');
    CHECK(write(s[0], "q", 1) == 1);
    CHECK(!check_record(s[1], 'q', 0, full));

    /* Only queued references keep these objects alive at receiver close. */
    CHECK(send_fd(s[0], a) == 1 && send_fd(s[0], b) == 1);
    CHECK(close(a) == 0 && close(b) == 0);
    CHECK(close(s[0]) == 0 && close(s[1]) == 0);
    CHECK(ipc_transport_stats(&after) == 0 && !after.audit_errors);
    CHECK(after.objects == before.objects && after.handles == before.handles);
    return 0;
}

static int receive_fd(int sock) {
    char tag;
    control_t ctl = {0};
    struct iovec vec = { &tag, 1 };
    struct msghdr msg = { .msg_iov=&vec, .msg_iovlen=1,
        .msg_control=ctl.bytes, .msg_controllen=sizeof(ctl.bytes) };
    CHECK(recvmsg(sock, &msg, 0) == 1 && tag == 'F');
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
    CHECK(c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS);
    CHECK(c->cmsg_len == CMSG_LEN(sizeof(int)));
    int fd;
    memcpy(&fd, CMSG_DATA(c), sizeof(fd));
    struct stat st;
    CHECK(fd >= 0 && fstat(fd, &st) == 0 && st.st_size == SIZE);
    CHECK(mmap(NULL, SIZE * 2, PROT_READ, MAP_SHARED, fd, 0) == MAP_FAILED);
    unsigned char *map = mmap(NULL, SIZE, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(map != MAP_FAILED);
    CHECK(close(fd) == 0);
    CHECK(map[0] == 0x73 && map[SIZE-1] == 0x9a);
    map[SIZE-1] = 0x4c;
    CHECK(munmap(map, SIZE) == 0);
    CHECK(write(sock, "!", 1) == 1);
    return 0;
}

/* The mapping, independently of its now closed descriptor, survives fork. */
static int inherited_mapping(void) {
    int fd = memfd_create("fork", 0);
    CHECK(fd >= 0 && ftruncate(fd, SIZE) == 0);
    unsigned char *map = mmap(NULL, SIZE, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(map != MAP_FAILED && close(fd) == 0);
    map[0] = 0x52;
    int child = fork(), status;
    CHECK(child >= 0);
    if (!child) {
        CHECK(map[0] == 0x52);
        map[0] = 0x8b;
        CHECK(munmap(map, SIZE) == 0);
        exit(0);
    }
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(map[0] == 0x8b);
    CHECK(munmap(map, SIZE) == 0);
    return 0;
}

int main(void) {
    CHECK(!queue_test());
    CHECK(!inherited_mapping());
    int s[2], status;
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0);
    int child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        close(s[0]);
        exit(receive_fd(s[1]));
    }
    close(s[1]);
    int fd = memfd_create("wlshmtest", 0);
    CHECK(fd >= 0 && ftruncate(fd, SIZE) == 0);
    unsigned char *map = mmap(NULL, SIZE, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(map != MAP_FAILED);
    CHECK(ftruncate(fd, SIZE / 2) < 0);
    map[0] = 0x73;
    map[SIZE-1] = 0x9a;
    CHECK(send_fd(s[0], fd) == 1);
    CHECK(close(fd) == 0);
    char ack;
    CHECK(read(s[0], &ack, 1) == 1 && ack == '!');
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(map[SIZE-1] == 0x4c);
    CHECK(munmap(map, SIZE) == 0);
    close(s[0]);
    printf("wlshmtest: PASS\n");
    fflush(stdout);
    return 0;
}
