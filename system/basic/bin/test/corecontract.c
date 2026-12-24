/* Exercise real traditional IPC workers, independent of the mailbox ABI. */
#include <ewoksys/ipc.h>
#include <ewoksys/ipc_serv.h>
#include <ewoksys/syscall.h>
#include <ewoksys/proc.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>

#define CHECK(x) do { if(!(x)) { printf("corecontract: FAIL line=%d %s\n", __LINE__, #x); return 1; } } while(0)
enum { ROUNDS = 16, EXIT_COOKIE = 73, POLLS = 3000 };
static const ewokos_addr_t high = ~(ewokos_addr_t)0 - 1024;
static int client_pid;
static unsigned next;

/* Two distinct tasks occupy slots until the main thread really parks.
 * Server and client have separate copies of these variables after fork. */
enum { HOLD = 100, PROBE = 101 };
static int admitted[2], released, parked, timed_out;
static int server_pid;

static void* hold_slot(void* arg) {
    int id = IPC_ERROR_RETRY;
    for(int i = 0; i < POLLS && id == IPC_ERROR_RETRY; ++i) {
        id = ipc_call_try(server_pid, HOLD, NULL, false);
        if(id == IPC_ERROR_RETRY) usleep(1000);
    }
    __atomic_store_n((int*)arg, id >= 0 ? 1 : -1, __ATOMIC_RELEASE);
    for(int i = 0; i < POLLS && !__atomic_load_n(&released, __ATOMIC_ACQUIRE); ++i)
        usleep(1000);
    return NULL;
}

static int limit_check(int server) {
    pthread_t threads[2];
    server_pid = server;
    for(int i = 0; i < 2; ++i)
        CHECK(!pthread_create(&threads[i], NULL, hold_slot, &admitted[i]));
    for(int j = 0; j < 2; ++j) {
        for(int i = 0; i < POLLS && !__atomic_load_n(&admitted[j], __ATOMIC_ACQUIRE); ++i)
            usleep(1000);
        CHECK(__atomic_load_n(&admitted[j], __ATOMIC_ACQUIRE) == 1);
    }
    CHECK(ipc_call_try(server, PROBE, NULL, false) == IPC_ERROR_RETRY);
    proto_t out;
    PF->init(&out);
    CHECK(!ipc_call(server, PROBE, NULL, &out));
    CHECK(proto_read_int(&out) == EXIT_COOKIE);
    PF->clear(&out);
    __atomic_store_n(&released, 1, __ATOMIC_RELEASE);
    for(int i = 0; i < 2; ++i) CHECK(!pthread_join(threads[i], NULL));
    return 0;
}

static void serve(int from, int cmd, proto_t* in, proto_t* out, void* unused) {
    (void)unused;
    if(cmd == HOLD) {
        for(int i = 0; i < POLLS; ++i) {
            if(__atomic_load_n(&parked, __ATOMIC_ACQUIRE)) return;
            procinfo_t info;
            if(!proc_info(client_pid, &info) && info.state == BLOCK && info.wait_for == server_pid) {
                __atomic_store_n(&parked, 1, __ATOMIC_RELEASE);
                return;
            }
            usleep(1000);
        }
        __atomic_store_n(&timed_out, 1, __ATOMIC_RELEASE);
        return;
    }
    if(cmd == PROBE) {
        PF->addi(out, __atomic_load_n(&parked, __ATOMIC_ACQUIRE) ? EXIT_COOKIE : -1);
        return;
    }
    if(from != client_pid || cmd != (int)next || proto_read_addr(in) != high + next) {
        PF->addi(out, -1);
        return;
    }
    /* Even commands are one-way. The odd reply must observe both calls. */
    next++;
    if(cmd & 1) {
        for(unsigned i = 0; i < 64; i++)
            PF->adda(out, high + next + i);
    }
}

static int poll_reply(int server, int id, proto_t* out) {
    for(int i = 0; i < POLLS; ++i) {
        int rc = ipc_reply_try(server, id, out);
        if(rc != IPC_ERROR_RETRY) return rc;
        usleep(1000);
    }
    return IPC_ERROR_RETRY;
}

static int client(int server) {
    for(int i = 0; i < POLLS && (int)syscall1(SYS_IPC_PING, server) != 0; i++)
        usleep(1000);
    CHECK((int)syscall1(SYS_IPC_PING, server) == 0);
    for(unsigned j = 0; j < 2 * ROUNDS; j++) {
        proto_t in, out;
        PF->init(&in)->adda(&in, high + j);
        PF->init(&out);
        int id = IPC_ERROR_RETRY;
        for(int i = 0; i < POLLS && id == IPC_ERROR_RETRY; i++) {
            id = ipc_call_try(server, j, &in, j & 1);
            if(id == IPC_ERROR_RETRY) usleep(1000);
        }
        PF->clear(&in);
        CHECK(id >= 0);
        if(j & 1) {
            CHECK(poll_reply(server, id, &out) == 0);
            for(unsigned i = 0; i < 64; i++)
                CHECK(proto_read_addr(&out) == high + j + 1 + i);
            /* SET_RETURN publishes before END retires the worker task.
             * A consumed reply may still report RETRY in that interval. */
            CHECK(poll_reply(server, id, &out) == IPC_ERROR_NO_READY);
        }
        PF->clear(&out);
    }
    CHECK(!limit_check(server));
    return EXIT_COOKIE;
}

int main(void) {
    int server = getpid();
    server_pid = server;
    CHECK((int)syscall0(SYS_SIGNAL_END) == -1);
    CHECK((int)syscall1(SYS_WAIT_PID, server) == -1);
    CHECK(ipc_call_try(server, 1, NULL, true) == IPC_ERROR_SELF);
    client_pid = fork();
    CHECK(client_pid >= 0);
    if(!client_pid) exit(client(server));
    int status = 0;
    CHECK(waitpid(client_pid, &status, WNOHANG) == 0);
    CHECK(!ipc_serv_run(serve, NULL, NULL, IPC_MULTI_TASK));
    int pid = 0;
    for(int i = 0; i < 2 * POLLS && !pid; i++) {
        pid = waitpid(client_pid, &status, WNOHANG);
        if(!pid) usleep(1000);
    }
    CHECK(pid == client_pid && WIFEXITED(status) && WEXITSTATUS(status) == EXIT_COOKIE);
    CHECK(next == 2 * ROUNDS);
    CHECK(__atomic_load_n(&parked, __ATOMIC_ACQUIRE));
    CHECK(!__atomic_load_n(&timed_out, __ATOMIC_ACQUIRE));
    printf("corecontract: process quota and wake PASS\n");
    printf("corecontract: PASS\n");
    return 0;
}
