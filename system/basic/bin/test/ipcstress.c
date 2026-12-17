#include <ewoksys/sys.h>
#include <ewoksys/posix_ipc.h>
#include <ewoksys/ipc_buffer.h>
#include <ewoksys/kernel_tic.h>
#include <mqueue.h>
#include <poll.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <sys/wait.h>

#define CHECK(x) do { if(!(x)) { printf("ipcstress: FAIL %d errno=%d %s\n", __LINE__, errno, #x); return 1; } } while(0)
#define EACH 128
#define WORKERS 3
static char payload[8192];

static int queue(int capacity, int size) {
    struct mq_attr attr = {.mq_maxmsg=capacity, .mq_msgsize=size};
    char name[32];
    snprintf(name, sizeof(name), "/p9-%d", getpid());
    int q = mq_open(name, O_RDWR|O_CREAT|O_EXCL, 0600, &attr);
    if(q >= 0 && mq_unlink(name)) {
        mq_close(q);
        return -1;
    }
    return q;
}

static int join(int pid) {
    int status;
    CHECK(waitpid(pid, &status, 0) >= 0 && WIFEXITED(status) && !WEXITSTATUS(status));
    return 0;
}

static int exchange(int input, int output, int index) {
    for(unsigned i=0; i<EACH; i++) {
        unsigned id = index*EACH + i;
        if(index < WORKERS) {
            memset(payload, id % 251, 2048);
            memcpy(payload, &id, sizeof(id));
            CHECK(!mq_send(input, payload, 2048, i%4));
        } else {
            unsigned priority;
            CHECK(mq_receive(input, payload, 2048, &priority) == 2048);
            memcpy(&id, payload, sizeof(id));
            CHECK(priority == id%4);
            for(unsigned j=sizeof(id); j<2048; j++)
                CHECK((unsigned char)payload[j] == id%251);
            CHECK(!mq_send(output, (char*)&id, sizeof(id), 0));
        }
    }
    return 0;
}

static int mpmc(void) {
    int input = queue(8, 2048), output = queue(8, sizeof(unsigned));
    CHECK(input >= 0 && output >= 0);
    int pids[WORKERS*2];
    for(int i=0; i<WORKERS*2; i++) {
        pids[i] = fork();
        CHECK(pids[i] >= 0);
        if(!pids[i]) exit(exchange(input, output, i));
    }
    unsigned char seen[EACH*WORKERS] = {0};
    for(unsigned i=0; i<sizeof(seen); i++) {
        unsigned id;
        CHECK(mq_receive(output, (char*)&id, sizeof(id), NULL) == sizeof(id));
        CHECK(id < sizeof(seen) && !seen[id]);
        seen[id] = 1;
    }
    for(int i=0; i<WORKERS*2; i++) CHECK(!join(pids[i]));
    CHECK(!mq_close(input) && !mq_close(output));
    printf("ipcstress: MPMC PASS %u messages\n", (unsigned)sizeof(seen));
    return 0;
}

static int frame_events(void) {
    ipc_transport_stats_t a, b;
    for(int i=0; i<2; i++) {
        px_key_t key = {123, i ? PX_VIDEO : PX_PRESENT, PX_READ};
        CHECK(!ipc_transport_stats(&a));
        int child = fork();
        CHECK(child >= 0);
        if(!child) {
            uint32_t epoch;
            exit(px_epoch(&epoch) || px_watch(epoch, px_now()+3000000, &key, 1));
        }
        for(int j=0; j<500; j++) {
            usleep(2000);
            CHECK(!ipc_transport_stats(&b));
            if(b.subscriptions != a.subscriptions) break;
        }
        CHECK(b.subscriptions != a.subscriptions);
        px_signal(i ? PX_PRESENT : PX_VIDEO, key.id, PX_READ);
        CHECK(!ipc_transport_stats(&a) && a.filtered > b.filtered && a.delivered == b.delivered);
        px_signal(key.type, key.id, PX_READ);
        CHECK(!ipc_transport_stats(&b) && b.delivered > a.delivered);
        CHECK(!join(child));
    }
    printf("ipcstress: frames PASS\n");
    return 0;
}

static int selective(void) {
    int a = queue(1, 1), b = queue(1, 1);
    CHECK(a >= 0 && b >= 0);
    ipc_transport_stats_t start, end;
    CHECK(!ipc_transport_stats(&start));
    unsigned baseline = start.subscriptions;
    int child = fork();
    CHECK(child >= 0);
    if(!child) {
        ipc_source_t src = {.type=IPC_SOURCE_QUEUE, .source.queue=a, .events=POLLIN};
        exit(ipc_wait_sources(&src, 1, 3000) != 1 || src.revents != POLLIN);
    }
    for(int i=0; i<500 && start.subscriptions == baseline; i++) {
        usleep(2000);
        CHECK(!ipc_transport_stats(&start));
    }
    CHECK(start.subscriptions != baseline);
    CHECK(!mq_send(b, "b", 1, 0));
    CHECK(!ipc_transport_stats(&end));
    CHECK(end.filtered > start.filtered && end.delivered == start.delivered);
    CHECK(!mq_send(a, "a", 1, 0) && !join(child));
    CHECK(!mq_close(a) && !mq_close(b));
    printf("ipcstress: selective PASS\n");
    return 0;
}

static int pressure(void) {
    ipc_transport_stats_t st;
    CHECK(!ipc_transport_stats(&st));
    unsigned denied = st.violations;
    int child = fork();
    CHECK(child >= 0);
    if(!child) {
        /* Deliberately exit with all descriptors and queued pages live. */
        for(int i=0; i<6; i++) {
            int q = queue(64, sizeof(payload));
            CHECK(q >= 0);
            for(int j=0; j<64; j++) {
                if(mq_send(q, payload, sizeof(payload), 0)) {
                    CHECK(errno == ENOMEM);
                    CHECK(!ipc_transport_stats(&st) && st.uid_bytes <= PX_UID_LIMIT && !st.audit_errors);
                    exit(0);
                }
            }
        }
        exit(1);
    }
    CHECK(!join(child));
    CHECK(!ipc_transport_stats(&st) && st.violations > denied && !st.audit_errors);
    CHECK(st.pool_bytes <= PX_POOL_LIMIT);
    CHECK(!ipc_transport_trim());
    CHECK(!ipc_transport_stats(&st) && !st.pool_bytes);
    return 0;
}

static int bench(void) {
    int q = queue(1, sizeof(payload));
    CHECK(q >= 0);
    ipc_transport_stats_t st;
    CHECK(!ipc_transport_stats(&st));
    static sys_info_t info;
    CHECK(!sys_get_sys_info(&info));
    unsigned hz = kernel_tic_fine_hz();
    int fine = kernel_tic_fine_available() && hz;
    printf("ipcperf: machine=%s arch=%s cores=%u page=%u timer_hz=%u fine=%d\n",
           info.machine, info.arch, info.cores, st.page_size, hz, fine);
    unsigned sizes[] = {64, 1024, 4096, 8192};
    for(unsigned i=0; i<4; i++) {
        unsigned sample[100];
        for(int j=-12; j<100; j++) {
            uint64_t a, b;
            CHECK(!(fine ? kernel_tic_fine_cnt(&a) : kernel_tic_nsec(&a)));
            CHECK(!mq_send(q, payload, sizes[i], 0));
            CHECK(mq_receive(q, payload, sizeof(payload), NULL) == sizes[i]);
            CHECK(!(fine ? kernel_tic_fine_cnt(&b) : kernel_tic_nsec(&b)) && b >= a);
            if(j < 0) continue;
            uint64_t elapsed = fine ? (b-a)*1000000000ULL/hz : b-a;
            CHECK(elapsed <= 0xffffffffu);
            unsigned ns = elapsed;
            int k = j;
            while(k && sample[k-1] > ns) {
                sample[k] = sample[k-1];
                k--;
            }
            sample[k] = ns;
        }
        printf("ipcperf: bytes=%u n=100 p50_ns=%u p95_ns=%u p99_ns=%u\n",
               sizes[i], sample[49], sample[94], sample[98]);
    }
    CHECK(!mq_close(q));
    return 0;
}

int main(int argc, char** argv) {
    setbuf(stdout, NULL);
    if(argc == 2 && !strcmp(argv[1], "--bench")) return bench();
    ipc_transport_stats_t a, b;
    CHECK(!ipc_transport_stats(&a));
    CHECK(!frame_events() && !selective() && !mpmc() && !pressure() && !bench());
    CHECK(!ipc_transport_stats(&b));
    CHECK(!b.audit_errors && b.hits > a.hits && b.objects == a.objects &&
          b.live_bytes == a.live_bytes && b.handles == a.handles && b.messages == a.messages);
    printf("ipcstress: PASS\n");
    return 0;
}
