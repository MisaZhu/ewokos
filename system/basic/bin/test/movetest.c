#include <ewoksys/cap.h>
#include <ewoksys/ipc_buffer.h>
#include <ewoksys/ipc_msg.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/syscall.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(expr) do { if(!(expr)) { \
    printf("movetest: FAIL line %d: %s\n", __LINE__, #expr); return 1; \
} } while(0)
#define SIZE 131073u
static char service[IPC_NAME_MAX], gate[IPC_NAME_MAX];

static int sender(void) {
    ipc_conn_t c, control;
    ipc_ticket_t ticket;
    ipc_buffer_t b, tmp;
    ewokos_addr_t result;
    uint64_t now;
    CHECK(ipc_connect(service, &c) == 0 && ipc_connect(gate, &control) == 0);
    CHECK(ipc_buffer_alloc(SIZE, &b) == 0);
    unsigned char* data = b.addr;
    strcpy(b.addr, "move.data");
    data[SIZE-1] = 77;
    CHECK(ipc_move(control, 0, b.handle, 0) == IPC_MSG_DENIED);
    CHECK(ipc_buffer_map(b.handle, IPC_BUFFER_RW, &tmp) == 0);
    CHECK(ipc_move(c, 0, b.handle, 0) == IPC_MSG_BUSY);
    CHECK(ipc_buffer_unmap(b.handle) == 0 && ipc_buffer_unmap(b.handle) == 0);
    CHECK(ipc_buffer_map(b.handle, IPC_BUFFER_READ, &tmp) == 0);
    CHECK(ipc_move(c, 0, b.handle, 0) == IPC_MSG_DENIED);
    CHECK(ipc_buffer_unmap(b.handle) == 0);
    CHECK(ipc_buffer_map(b.handle, IPC_BUFFER_RW, &tmp) == 0);
    CHECK(ipc_move_async(c, 0, b.handle, 0, &ticket) == 0);
    ipc_ticket_t extra;
    CHECK(ipc_move_async(c, 1, b.handle, 0, &extra) == IPC_MSG_AGAIN);
    CHECK(ipc_buffer_free(b.handle) == IPC_MSG_BUSY);
    CHECK((int)syscall3(SYS_IPC_MSG, EWOK_MB_CONNECT, 0, (ewokos_addr_t)data) == IPC_MSG_INVALID);
    CHECK(ipc_cancel(ticket) == 0 && data[SIZE-1] == 77);
    CHECK(kernel_tic(NULL, &now) == 0);
    CHECK(ipc_move(c, 0, b.handle, now+20000) == IPC_MSG_TIMEOUT);
    CHECK(data[SIZE-1] == 77);

    /* The parent has exhausted its object quota and will reject this move. */
    CHECK(ipc_send_scalar(control, 1, b.handle, 0, 0, 0) == 0);
    CHECK(ipc_move(c, 1, b.handle, 0) == IPC_MSG_LIMIT);
    CHECK(data[SIZE-1] == 77);
    CHECK(ipc_move(c, 2, b.handle, 0) == 0);
    CHECK(ipc_buffer_info(b.handle, &tmp) == IPC_MSG_CLOSED);
    CHECK(ipc_buffer_free(b.handle) == IPC_MSG_CLOSED);
    CHECK((int)syscall3(SYS_IPC_MSG, EWOK_MB_CONNECT, 0, (ewokos_addr_t)data) == IPC_MSG_INVALID);

    int slot = cap_mint(CAP_PROCESS, CAP_R | CAP_GRANT, getpid(), 0);
    CHECK(slot >= 0);
    CHECK(ipc_grant(control, 3, slot, CAP_R, 0) == IPC_MSG_DENIED);
    CHECK(ipc_grant(c, 3, 0, CAP_R, 0) == IPC_MSG_DENIED); /* root */
    CHECK(ipc_grant(c, 3, slot, 0, 0) == IPC_MSG_INVALID);
    CHECK(ipc_grant(c, 3, slot, CAP_W, 0) == IPC_MSG_DENIED);
    CHECK(ipc_grant(c, 3, CNODE_SLOTS, CAP_R, 0) == IPC_MSG_INVALID);
    CHECK(ipc_grant_async(c, 9, slot, CAP_R, 0, &ticket) == 0);
    CHECK(ipc_cancel(ticket) == 0);
    CHECK(ipc_grant_async(c, 3, slot, CAP_R, 0, &ticket) == 0);
    CHECK(cap_revoke(slot) == 0);
    CHECK(cap_mint(CAP_IRQ, CAP_R, 7, 0) == slot);
    CHECK(ipc_send_scalar(control, 3, 0, 0, 0, 0) == 0);
    CHECK(ipc_wait(ticket, &result, 0) == 0 && result == 0);
    CHECK(ipc_grant(c, 4, slot, CAP_R, 0) == IPC_MSG_DENIED);
    CHECK(cap_revoke(slot) == 0);
    slot = cap_mint(CAP_PROCESS, CAP_R | CAP_GRANT, getpid(), 0);
    int restricted = cap_mint(CAP_PROCESS, CAP_R, getpid(), 0);
    CHECK(slot >= 0 && restricted >= 0 && cap_revoke(0) == 0);
    CHECK(ipc_grant(c, 4, restricted, CAP_R, 0) == IPC_MSG_DENIED);
    CHECK(ipc_grant(c, 4, slot, CAP_R, 0) == IPC_MSG_LIMIT);
    CHECK(ipc_grant(c, 5, slot, CAP_R, 0) == 0);
    cap_info_t info;
    CHECK(cap_get(slot, &info) == 0 && info.cap.rights == (CAP_R | CAP_GRANT));
    CHECK(ipc_buffer_alloc(1, &b) == 0);
    CHECK(ipc_move_async(c, 6, b.handle, 0, &ticket) == 0);
    CHECK(ipc_send_scalar(control, 6, 0, 0, 0, 0) == 0);
    CHECK(ipc_wait(ticket, &result, 0) == IPC_MSG_CLOSED);
    CHECK(ipc_buffer_info(b.handle, &tmp) == 0 && tmp.addr == b.addr);
    CHECK(ipc_buffer_free(b.handle) == 0);
    return 0;
}

int main(void) {
    setbuf(stdout, NULL);
    snprintf(service, sizeof(service), "move.%d", getpid());
    snprintf(gate, sizeof(gate), "move.gate.%d", getpid());
    ipc_endpoint_t ep, barrier;
    ipc_envelope_t env;
    ipc_buffer_t owned[IPC_BUFFER_MAX_COUNT], moved;
    CHECK(ipc_endpoint_create_ex(1, 8, &ep) == IPC_MSG_INVALID);
    CHECK(ipc_endpoint_create_ex(1, IPC_ACCEPT_MOVE | IPC_ACCEPT_CAP, &ep) == 0);
    CHECK(ipc_publish(ep, service) == 0);
    CHECK(ipc_endpoint_create(1, &barrier) == 0 && ipc_publish(barrier, gate) == 0);
    /* Like captest, this fixture needs root to manufacture test caps. */
    cap_info_t initial;
    CHECK(cap_get(0, &initial) == 0 && initial.cap.type == CAP_ROOT);
    int child = fork();
    CHECK(child >= 0);
    if(!child)
        exit(sender());

    CHECK(ipc_receive(barrier, &env) == 0 && env.msg.opcode == 1);
    ipc_mem_t old = env.msg.args[0];
    for(unsigned i = 0; i < IPC_BUFFER_MAX_COUNT; i++)
        CHECK(ipc_buffer_alloc(1, &owned[i]) == 0);
    CHECK(ipc_receive(ep, &env) == IPC_MSG_LIMIT);
    for(unsigned i = 0; i < IPC_BUFFER_MAX_COUNT; i++)
        CHECK(ipc_buffer_free(owned[i].handle) == 0);
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 2 && !env.reply);
    CHECK(ipc_moved_buffer(&env, &moved) == 0 && moved.handle != old);
    CHECK(moved.size == SIZE && moved.rights == IPC_BUFFER_RW && moved.map_refs == 1);
    CHECK(((unsigned char*)moved.addr)[SIZE-1] == 77);
    ((unsigned char*)moved.addr)[SIZE-1] = 88;
    CHECK(ipc_buffer_unmap(moved.handle) == 0);
    CHECK(ipc_buffer_map(moved.handle, IPC_BUFFER_READ, &moved) == 0);
    CHECK(((unsigned char*)moved.addr)[SIZE-1] == 88);
    CHECK(ipc_buffer_free(moved.handle) == 0);
    printf("movetest: ownership PASS\n");

    CHECK(ipc_receive(barrier, &env) == 0 && env.msg.opcode == 3);
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.type == IPC_MSG_CAP && !env.reply);
    CHECK(env.msg.args[1] == CAP_PROCESS && env.msg.args[2] == CAP_R);
    cap_info_t info;
    int slot = env.msg.args[0];
    CHECK(cap_get(slot, &info) == 0 && info.cap.type == CAP_PROCESS);
    CHECK(info.cap.obj.proc.pid == child && info.cap.obj.proc.uuid == env.sender_uuid);
    CHECK(info.cap.rights == CAP_R && cap_revoke(slot) == 0);
    int last = -1, next;
    while((next = cap_mint(CAP_IRQ, CAP_R, 1, 0)) >= 0)
        last = next;
    CHECK(last >= 0 && ipc_receive(ep, &env) == IPC_MSG_LIMIT);
    CHECK(cap_revoke(0) == 0);
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 5);
    CHECK(env.msg.args[0] == 0 && cap_revoke(0) == 0);
    CHECK(ipc_receive(barrier, &env) == 0 && env.msg.opcode == 6);
    CHECK(ipc_endpoint_close(ep) == 0);
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(ipc_endpoint_close(barrier) == 0);
    printf("movetest: PASS\n");
    return 0;
}
