#include <ewoksys/ipc_buffer.h>
#include <ewoksys/ipc_msg.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/proc.h>
#include <ewoksys/syscall.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(expr) do { if(!(expr)) { \
    printf("lendtest: FAIL line %d: %s\n", __LINE__, #expr); return 1; \
} } while(0)

#define SIZE 131073u
static char service[IPC_NAME_MAX], gate[IPC_NAME_MAX], ack[IPC_NAME_MAX];

/* Exercise the actual page-table checks without faulting the test. All
 * buffers start with a non-existent service name and have a zero suffix. */
static int read_probe(void* addr) {
    return (int)syscall3(SYS_IPC_MSG, EWOK_MB_CONNECT, 0, (ewokos_addr_t)addr);
}

static int write_probe(ipc_mem_t spare, void* addr) {
    return (int)syscall3(SYS_IPC_MSG, EWOK_MB_BUFFER_INFO, spare, (ewokos_addr_t)addr);
}

static int client(void) {
    ipc_endpoint_t ready;
    ipc_conn_t c, control;
    ipc_ticket_t ticket, other;
    ipc_buffer_t b, spare, tmp;
    ipc_envelope_t env;
    ewokos_addr_t result;
    uint64_t now;
    CHECK(ipc_endpoint_create(1, &ready) == 0 && ipc_publish(ready, ack) == 0);
    CHECK(ipc_connect(service, &c) == 0 && ipc_connect(gate, &control) == 0);
    CHECK(ipc_buffer_alloc(SIZE, &b) == 0 && ipc_buffer_alloc(64, &spare) == 0);
    unsigned char* bytes = b.addr;
    ipc_submit_t* raw = b.addr;
    memset(raw, 0, sizeof(*raw));
    raw->env.msg.args[0] = b.handle;
    raw->env.msg.args[1] = IPC_BUFFER_READ;
    CHECK((int)syscall3(SYS_IPC_MSG, EWOK_MB_LEND_ASYNC, c, (ewokos_addr_t)raw) == IPC_MSG_INVALID);
    memset(raw, 0, sizeof(*raw));
    strcpy(b.addr, "lendtest.data");
    bytes[SIZE-1] = 23;
    CHECK(ipc_buffer_map(b.handle, IPC_BUFFER_RW, &tmp) == 0);
    CHECK(ipc_lend_async(c, 1, b.handle, IPC_BUFFER_READ, 0, &ticket) == IPC_MSG_BUSY);
    CHECK(ipc_buffer_unmap(b.handle) == 0);
    CHECK(ipc_lend_async(c, 1, b.handle, IPC_BUFFER_WRITE, 0, &ticket) == IPC_MSG_INVALID);
    CHECK(ipc_lend_async(c, 1, b.handle, IPC_BUFFER_READ, 0, &ticket) == 0);
    CHECK(read_probe(bytes) == IPC_MSG_INVALID);
    CHECK(write_probe(spare.handle, bytes) == IPC_MSG_INVALID);
    CHECK(ipc_buffer_map(b.handle, IPC_BUFFER_RW, &tmp) == IPC_MSG_BUSY);
    CHECK(ipc_buffer_unmap(b.handle) == IPC_MSG_BUSY);
    CHECK(ipc_buffer_free(b.handle) == IPC_MSG_BUSY);
    CHECK(ipc_lend_async(c, 1, b.handle, IPC_BUFFER_RW, 0, &other) == IPC_MSG_BUSY);
    CHECK(ipc_cancel(ticket) == 0 && bytes[SIZE-1] == 23);
    CHECK(kernel_tic(NULL, &now) == 0);
    CHECK(ipc_lend_async(c, 1, b.handle, IPC_BUFFER_READ, now+20000, &ticket) == 0);
    CHECK(ipc_wait(ticket, &result, 0) == IPC_MSG_TIMEOUT);
    CHECK(bytes[SIZE-1] == 23);
    CHECK(ipc_send_scalar(c, 10, 0, 0, 0, 0) == 0);
    CHECK(ipc_send_scalar(c, 11, 0, 0, 0, 0) == 0);
    CHECK(ipc_lend_async(c, 2, b.handle, IPC_BUFFER_RW, 0, &ticket) == IPC_MSG_AGAIN);
    CHECK(read_probe(bytes) == IPC_MSG_CLOSED);
    CHECK(ipc_send_scalar(control, 1, 0, 0, 0, 0) == 0);
    CHECK(ipc_buffer_unmap(b.handle) == 0);
    CHECK(ipc_buffer_map(b.handle, IPC_BUFFER_READ, &tmp) == 0);
    CHECK(ipc_lend_mut(c, 2, b.handle, 0, &result) == IPC_MSG_DENIED);
    CHECK(ipc_lend(c, 20, b.handle, 0, &result) == 0 && result == 23);
    CHECK(write_probe(spare.handle, bytes) == IPC_MSG_INVALID);
    CHECK(bytes[SIZE-1] == 23);
    CHECK(ipc_buffer_unmap(b.handle) == 0);
    CHECK(ipc_buffer_map(b.handle, IPC_BUFFER_RW, &tmp) == 0);
    CHECK(ipc_lend_mut(c, 21, b.handle, 0, &result) == 0 && result == 42);
    CHECK(bytes[SIZE-1] == 42);

    for(unsigned i = 0; i < 3; i++) {
        CHECK(ipc_lend_async(c, 30+i, b.handle, IPC_BUFFER_RW, 0, &ticket) == 0);
        CHECK(ipc_receive(ready, &env) == 0 && env.msg.opcode == i);
        CHECK(read_probe(bytes) == IPC_MSG_INVALID);
        if(i == 2)
            return 0; /* exit while the peer has a live mapping */
        if(i == 0)
            CHECK(ipc_cancel(ticket) == IPC_MSG_DELIVERED);
        else {
            CHECK(kernel_tic(NULL, &now) == 0);
            CHECK(ipc_wait(ticket, &result, now + 20000) == IPC_MSG_TIMEOUT);
        }
        CHECK(bytes[SIZE-1] == 50+i);
        CHECK(ipc_send_scalar(control, 2, 0, 0, 0, 0) == 0);
    }
    return 1;
}

static int server(void) {
    ipc_endpoint_t ep, barrier;
    ipc_conn_t notify;
    ipc_buffer_t spare;
    ipc_envelope_t env, signal;
    ipc_borrow_view_t view;
    CHECK(ipc_endpoint_create(2, &ep) == 0 && ipc_publish(ep, service) == 0);
    CHECK(ipc_endpoint_create(1, &barrier) == 0 && ipc_publish(barrier, gate) == 0);
    CHECK(ipc_buffer_alloc(1, &spare) == 0);
    int child = fork();
    CHECK(child >= 0);
    if(!child)
        exit(client());
    CHECK(ipc_receive(barrier, &signal) == 0 && ipc_connect(ack, &notify) == 0);
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 10);
    CHECK(ipc_borrow_view(&env, &view) == IPC_MSG_INVALID);
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 11);
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 20);
    CHECK(env.msg.type == IPC_MSG_BORROW && ipc_borrow_view(&env, &view) == 0);
    CHECK(view.size == SIZE && view.capacity >= SIZE && view.rights == IPC_BUFFER_READ);
    CHECK(read_probe(view.addr) == IPC_MSG_CLOSED);
    CHECK(write_probe(spare.handle, view.addr) == IPC_MSG_INVALID);
    CHECK((int)syscall2(SYS_MUNMAP, (ewokos_addr_t)view.addr, view.capacity) < 0);
    CHECK((int)syscall3(SYS_MPROTECT, (ewokos_addr_t)view.addr, view.capacity,
                EWOK_PROT_READ | EWOK_PROT_WRITE) < 0);
    CHECK(ipc_reply_receive(ep, env.reply, ((unsigned char*)view.addr)[SIZE-1], &env) == 0);
    CHECK(env.msg.opcode == 21 && env.msg.type == IPC_MSG_BORROW_MUT);
    CHECK(ipc_borrow_view(&env, &view) == 0 && view.rights == IPC_BUFFER_RW);
    ((unsigned char*)view.addr)[SIZE-1] = 42;
    CHECK(ipc_return_memory(env.reply, 42) == 0);
    CHECK(read_probe(view.addr) == IPC_MSG_INVALID);
    CHECK(ipc_return_memory(env.reply, 0) == IPC_MSG_CLOSED);
    for(unsigned i = 0; i < 3; i++) {
        CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 30+i);
        CHECK(ipc_borrow_view(&env, &view) == 0);
        ((unsigned char*)view.addr)[SIZE-1] = 50+i;
        CHECK(ipc_send_scalar(notify, i, 0, 0, 0, 0) == 0);
        if(i == 2) {
            int status = -1;
            CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
        }
        else
            CHECK(ipc_receive(barrier, &signal) == 0);
        CHECK(read_probe(view.addr) == IPC_MSG_INVALID);
        CHECK(ipc_return_memory(env.reply, 0) == IPC_MSG_CLOSED);
    }
    CHECK(ipc_buffer_free(spare.handle) == 0);
    CHECK(ipc_endpoint_close(ep) == 0 && ipc_endpoint_close(barrier) == 0);
    return 0;
}

static int peer_cleanup(int mode) {
    ipc_buffer_t b;
    CHECK(ipc_buffer_alloc(SIZE, &b) == 0);
    int child = fork();
    CHECK(child >= 0);
    if(!child) {
        ipc_endpoint_t ep;
        ipc_envelope_t env;
        ipc_borrow_view_t view;
        CHECK(ipc_endpoint_create(1, &ep) == 0 && ipc_publish(ep, service) == 0);
        CHECK(ipc_receive(ep, &env) == 0 && ipc_borrow_view(&env, &view) == 0);
        ((unsigned char*)view.addr)[SIZE-1] = 99;
        if(mode == 1) {
            CHECK(ipc_endpoint_close(ep) == 0);
            CHECK(read_probe(view.addr) == IPC_MSG_INVALID);
        }
        if(mode == 2) {
            proc_exec("/bin/lendtest exec");
            exit(1);
        }
        exit(0);
    }
    ipc_conn_t c;
    int rc = IPC_MSG_CLOSED;
    for(int i = 0; i < 500 && rc == IPC_MSG_CLOSED; i++) {
        usleep(10000);
        rc = ipc_connect(service, &c);
    }
    CHECK(rc == 0);
    ewokos_addr_t result;
    CHECK(ipc_lend_mut(c, 40, b.handle, 0, &result) == IPC_MSG_CLOSED);
    CHECK(((unsigned char*)b.addr)[SIZE-1] == 99);
    CHECK(ipc_buffer_free(b.handle) == 0);
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    return 0;
}

int main(int argc, char** argv) {
    setbuf(stdout, NULL);
    if(argc == 2 && !strcmp(argv[1], "exec"))
        return 0;
    snprintf(service, sizeof(service), "lend.%d", getpid());
    snprintf(gate, sizeof(gate), "lend.gate.%d", getpid());
    snprintf(ack, sizeof(ack), "lend.ack.%d", getpid());
    CHECK(server() == 0);
    printf("lendtest: loan lifecycle PASS\n");
    for(int i = 0; i < 3; i++)
        CHECK(peer_cleanup(i) == 0);
    printf("lendtest: PASS\n");
    return 0;
}
