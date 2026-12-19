#include <ewoksys/cap.h>
#include <ewoksys/ipc_buffer.h>
#include <ewoksys/ipc_msg.h>
#include <ewoksys/syscall.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(x) do { if(!(x)) { printf("regiontest: FAIL %d %s\n", __LINE__, #x); return 1; } } while(0)
#define SIZE 32771u
#define OFFSET 16381u
#define LENGTH (SIZE - OFFSET)
static char gate[IPC_NAME_MAX], ack[IPC_NAME_MAX];

static int quiescent(void) {
    ipc_region_stats_t s;
    CHECK(!ipc_region_stats(&s));
    CHECK(!s.active && !s.bytes && !s.inflight && !s.pins);
    return 0;
}

static int quota(ipc_conn_t c, unsigned count, unsigned size) {
    ipc_buffer_t b[IPC_REGION_MAX_COUNT+1];
    ipc_region_t r[IPC_REGION_MAX_COUNT+1];
    for(unsigned i=0; i<=count; i++) {
        CHECK(!ipc_buffer_alloc(i == count ? 1 : size, &b[i]));
        CHECK(ipc_region_register(c, b[i].handle, IPC_BUFFER_READ, &r[i]) ==
              (i == count ? IPC_MSG_LIMIT : 0));
    }
    ipc_region_stats_t s;
    CHECK(!ipc_region_stats(&s) && s.active == count && s.bytes == count*b[0].capacity);
    for(unsigned i=0; i<count; i++)
        CHECK(!ipc_region_unregister(r[i]));
    for(unsigned i=0; i<=count; i++)
        CHECK(!ipc_buffer_free(b[i].handle));
    return quiescent();
}

static int owner(int pid) {
    ipc_service_t a = {0}, b = {0};
    ipc_conn_t control;
    ipc_endpoint_t ready;
    ipc_envelope_t signal;
    CHECK(!ipc_resolve(pid, &a) && (a.features & IPC_SERVICE_REGION));
    CHECK(!ipc_resolve(pid, &b) && a.conn != b.conn);
    CHECK(!ipc_endpoint_create(1, &ready) && !ipc_publish(ready, ack));
    CHECK(!ipc_connect(gate, &control));
    CHECK(!quota(a.conn, IPC_REGION_MAX_COUNT, 1));
    CHECK(!quota(a.conn, 2, IPC_REGION_MAX_BYTES/2));
    ipc_buffer_t buf;
    CHECK(!ipc_buffer_alloc(SIZE, &buf));
    unsigned char* data = buf.addr;
    data[OFFSET] = 17;
    data[SIZE-1] = 25;
    ipc_region_t old, r;
    CHECK(!ipc_region_register(a.conn, buf.handle, IPC_BUFFER_READ, &old));
    CHECK(!ipc_region_unregister(old));
    CHECK(!ipc_region_register(a.conn, buf.handle, IPC_BUFFER_READ, &r));
    CHECK(r.generation != old.generation);
    CHECK(ipc_region_unregister(old) == IPC_MSG_CLOSED);
    ipc_packet_t q = {.rights=IPC_BUFFER_READ};
    CHECK(ipc_region_submit(a.conn, &q, old, OFFSET, LENGTH) == IPC_MSG_CLOSED);
    CHECK(ipc_region_submit(b.conn, &q, r, OFFSET, LENGTH) == IPC_MSG_DENIED);
    CHECK(ipc_region_submit(a.conn, &q, r, OFFSET, LENGTH+1) == IPC_MSG_INVALID);
    CHECK(ipc_region_submit(a.conn, &q, r, ~0u, 2) == IPC_MSG_INVALID);
    q.rights = IPC_BUFFER_RW;
    CHECK(ipc_region_submit(a.conn, &q, r, OFFSET, LENGTH) == IPC_MSG_DENIED);
    q.rights = IPC_BUFFER_READ;
    /* Peer is waiting on a different endpoint, so cancellation wins. */
    CHECK(!ipc_region_submit(a.conn, &q, r, OFFSET, LENGTH));
    CHECK(ipc_region_unregister(r) == IPC_MSG_BUSY);
    CHECK(!ipc_cancel(q.env.reply));
    ipc_region_stats_t start, s;
    CHECK(!ipc_region_stats(&start) && !start.inflight);
    CHECK(!ipc_send_scalar(control, 1, 0, 0, 0, 0));
    ipc_packet_t second = {.rights=IPC_BUFFER_READ};
    CHECK(!ipc_region_submit(a.conn, &q, r, OFFSET, LENGTH));
    CHECK(!ipc_region_submit(a.conn, &second, r, SIZE-1, 1));
    CHECK(!ipc_receive(ready, &signal) && signal.msg.opcode == 1);
    CHECK(!ipc_region_stats(&s) && s.inflight == 2);
    CHECK(ipc_cancel(q.env.reply) == IPC_MSG_BUSY);
    CHECK(ipc_region_unregister(r) == IPC_MSG_BUSY);
    CHECK(!ipc_send_scalar(control, 2, 0, 0, 0, 0));
    CHECK(!ipc_packet_wait(&second) && second.result == 25);
    CHECK(!ipc_packet_wait(&q) && q.result == 42);
    CHECK(!ipc_region_stats(&s) && !s.inflight && s.maps == start.maps+1 && s.reuses == start.reuses+1);
    CHECK(!ipc_region_unregister(r));
    CHECK(!ipc_region_register(a.conn, buf.handle, IPC_BUFFER_RW, &r));
    q = (ipc_packet_t){.rights=IPC_BUFFER_RW};
    CHECK(!ipc_region_submit(a.conn, &q, r, OFFSET, LENGTH));
    CHECK(!ipc_receive(ready, &signal) && signal.msg.opcode == 2);
    CHECK(!ipc_disconnect(a.conn));
    CHECK(!ipc_send_scalar(control, 3, 0, 0, 0, 0));
    CHECK(!ipc_packet_wait(&q) && data[SIZE-1] == 99);
    CHECK(!quiescent());
    CHECK(!ipc_region_register(b.conn, buf.handle, IPC_BUFFER_RW, &r));
    q = (ipc_packet_t){.rights=IPC_BUFFER_RW};
    CHECK(!ipc_region_submit(b.conn, &q, r, OFFSET, LENGTH));
    CHECK(!ipc_receive(ready, &signal) && signal.msg.opcode == 3);
    return 0; /* Exit with an accepted request. */
}

static int service(void) {
    ipc_endpoint_t ep, barrier;
    CHECK(!ipc_endpoint_create(4, &ep) && !ipc_advertise(ep, IPC_SERVICE_REGION));
    CHECK(!ipc_endpoint_create(1, &barrier) && !ipc_publish(barrier, gate));
    int pid = getpid(), child = fork();
    CHECK(child >= 0);
    if(!child) exit(owner(pid));
    ipc_conn_t notify;
    ipc_envelope_t signal;
    CHECK(!ipc_receive(barrier, &signal) && signal.msg.opcode == 1);
    CHECK(!ipc_connect(ack, &notify));
    ipc_packet_t q, second;
    ipc_borrow_view_t v, tail;
    CHECK(!ipc_packet_receive(ep, &q) && !ipc_borrow_view(&q.env, &v));
    CHECK(v.size == LENGTH && v.capacity == LENGTH && v.rights == IPC_BUFFER_READ);
    CHECK(!ipc_packet_receive(ep, &second) && !ipc_borrow_view(&second.env, &tail));
    CHECK(tail.size == 1 && tail.addr == (char*)v.addr+LENGTH-1);
    /* Probe write access without faulting on a read-only page. */
    ipc_buffer_t spare;
    CHECK(!ipc_buffer_alloc(1, &spare));
    CHECK((int)syscall3(SYS_IPC_MSG, EWOK_MB_BUFFER_INFO, spare.handle, (ewokos_addr_t)v.addr) == IPC_MSG_INVALID);
    CHECK(!ipc_buffer_free(spare.handle));
    CHECK(!ipc_send_scalar(notify, 1, 0, 0, 0, 0));
    CHECK(!ipc_receive(barrier, &signal) && signal.msg.opcode == 2);
    CHECK(ipc_packet_cancel_pending(q.env.reply) == 1);
    second.result = *(unsigned char*)tail.addr;
    q.result = *(unsigned char*)v.addr + second.result;
    CHECK(!ipc_packet_reply(&second) && !ipc_packet_reply(&q));
    CHECK(!ipc_packet_receive(ep, &q) && !ipc_borrow_view(&q.env, &v));
    CHECK(v.rights == IPC_BUFFER_RW && v.size == LENGTH);
    CHECK(!ipc_send_scalar(notify, 2, 0, 0, 0, 0));
    CHECK(!ipc_receive(barrier, &signal) && signal.msg.opcode == 3);
    ((unsigned char*)v.addr)[LENGTH-1] = 99;
    CHECK(!ipc_packet_reply(&q));
    CHECK(!ipc_packet_receive(ep, &q) && !ipc_borrow_view(&q.env, &v));
    CHECK(!ipc_send_scalar(notify, 3, 0, 0, 0, 0));
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && !WEXITSTATUS(status));
    CHECK(!ipc_endpoint_close(ep));
    CHECK(((volatile unsigned char*)v.addr)[LENGTH-1] == 99);
    CHECK(!ipc_packet_reply(&q));
    CHECK((int)syscall3(SYS_IPC_MSG, EWOK_MB_CONNECT, 0, (ewokos_addr_t)v.addr) == IPC_MSG_INVALID);
    CHECK(!ipc_endpoint_close(barrier));
    return 0;
}

static int peer_exit(void) {
    int child = fork();
    CHECK(child >= 0);
    if(!child) {
        ipc_endpoint_t ep;
        ipc_packet_t q;
        ipc_borrow_view_t v;
        CHECK(!ipc_endpoint_create(1, &ep) && !ipc_advertise(ep, IPC_SERVICE_REGION));
        CHECK(!ipc_packet_receive(ep, &q) && !ipc_borrow_view(&q.env, &v));
        *(volatile unsigned char*)v.addr = 71;
        exit(0);
    }
    ipc_service_t peer = {0};
    int rc = IPC_MSG_CLOSED;
    for(int i=0; i<500 && rc == IPC_MSG_CLOSED; i++) {
        usleep(10000);
        rc = ipc_resolve(child, &peer);
    }
    CHECK(!rc);
    ipc_region_t r;
    ipc_buffer_t b;
    ipc_packet_t q = {.rights=IPC_BUFFER_RW};
    CHECK(!ipc_buffer_alloc(1, &b));
    CHECK(!ipc_region_register(peer.conn, b.handle, IPC_BUFFER_RW, &r));
    CHECK(!ipc_region_submit(peer.conn, &q, r, 0, 1));
    CHECK(ipc_packet_wait(&q) == IPC_MSG_CLOSED);
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && !WEXITSTATUS(status));
    CHECK(*(unsigned char*)b.addr == 71 && !ipc_buffer_free(b.handle));
    return quiescent();
}

static int dma(void) {
    ipc_buffer_t b;
    ipc_dma_pin_t pin;
    CHECK(!ipc_buffer_alloc(SIZE, &b));
    CHECK(ipc_buffer_pin(b.handle, &pin) == IPC_MSG_DENIED);
    CHECK(!ipc_buffer_free(b.handle));
    CHECK(!ipc_buffer_alloc_dma(SIZE, &b));
    CHECK(!ipc_buffer_pin(b.handle, &pin) && pin.phys && pin.size >= SIZE);
    CHECK(ipc_buffer_free(b.handle) == IPC_MSG_BUSY);
    ipc_region_stats_t s;
    CHECK(!ipc_region_stats(&s) && s.pins == 1);
    CHECK(!ipc_buffer_unpin(pin));
    CHECK(ipc_buffer_unpin(pin) == IPC_MSG_CLOSED);
    int slot = -1;
    for(int i=0; i<CNODE_SLOTS; i++) {
        cap_info_t info;
        CHECK(!cap_get(i, &info));
        if(info.cap.type == CAP_DMA) slot = i;
    }
    CHECK(slot >= 0 && !cap_revoke(slot));
    CHECK(ipc_buffer_pin(b.handle, &pin) == IPC_MSG_DENIED);
    CHECK(!ipc_buffer_free(b.handle));
    CHECK(ipc_buffer_alloc_dma(SIZE, &b) == IPC_MSG_DENIED);
    return quiescent();
}

int main(void) {
    setbuf(stdout, NULL);
    snprintf(gate, sizeof(gate), "region.gate.%d", getpid());
    snprintf(ack, sizeof(ack), "region.ack.%d", getpid());
    CHECK(!service());
    CHECK(!peer_exit());
    printf("regiontest: lifecycle PASS\n");
    CHECK(!dma());
    printf("regiontest: DMA PASS\n");
    printf("regiontest: PASS\n");
    return 0;
}
