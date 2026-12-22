#include <ewoksys/ipc_buffer.h>
#include <ewoksys/ipc_msg.h>
#include <ewoksys/sys.h>
#include <ewoksys/syscall.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(x) do { if(!(x)) { printf("memcontract: FAIL line %d %s\n", __LINE__, #x); return 1; } } while(0)

/* No server receive. All submissions remain queued until cancelled or
 * disconnected. Check that each rejected transition leaves the old view
 * intact, including a one-byte tail in the second page. */
static int owner(int pid, unsigned page) {
    ipc_service_t service = {0};
    CHECK(ipc_resolve(pid, &service) == 0);
    ipc_conn_t c = service.conn;
    ipc_buffer_t buf, view;
    ipc_region_t region;
    ipc_region_stats_t stats;
    CHECK(!ipc_buffer_alloc(page + 1, &buf));
    CHECK(buf.capacity == 2 * page);
    unsigned char* data = buf.addr;
    data[page - 1] = 41;
    data[page] = 42;

    CHECK(!ipc_buffer_map(buf.handle, IPC_BUFFER_RW, &view));
    CHECK(ipc_region_register(c, buf.handle, IPC_BUFFER_READ, &region) == IPC_MSG_BUSY);
    CHECK(!ipc_buffer_info(buf.handle, &view) && view.map_refs == 2);
    CHECK(!ipc_buffer_unmap(buf.handle) && !ipc_buffer_unmap(buf.handle));
    CHECK(ipc_region_register(c, buf.handle, IPC_BUFFER_READ, &region) == IPC_MSG_DENIED);
    CHECK(!ipc_buffer_map(buf.handle, IPC_BUFFER_READ, &view));
    CHECK(ipc_region_register(c, buf.handle, IPC_BUFFER_RW, &region) == IPC_MSG_DENIED);
    CHECK(!ipc_region_stats(&stats) && !stats.active && !stats.inflight && !stats.bytes);

    /* A denied copyout must not take another mapping reference. */
    CHECK((int)syscall3(SYS_IPC_MSG, EWOK_MB_BUFFER_MAP, buf.handle,
            (ewokos_addr_t)view.addr) == IPC_MSG_INVALID);
    CHECK(!ipc_buffer_info(buf.handle, &view) && view.map_refs == 1 &&
            view.rights == IPC_BUFFER_READ && view.addr == buf.addr);
    CHECK(!ipc_region_register(c, buf.handle, IPC_BUFFER_READ, &region));
    CHECK(ipc_buffer_unmap(buf.handle) == IPC_MSG_BUSY);
    CHECK(ipc_buffer_free(buf.handle) == IPC_MSG_BUSY);
    CHECK(!ipc_region_stats(&stats) && stats.active == 1 && stats.bytes == 2 * page);

    ipc_packet_t packet = {.rights = IPC_BUFFER_READ};
    CHECK(ipc_region_submit(c, &packet, region, page, 2) == IPC_MSG_INVALID);
    CHECK(!ipc_region_submit(c, &packet, region, page - 1, 2));
    ipc_reply_t first = packet.env.reply;
    CHECK(first && !ipc_cancel(first));
    CHECK(!ipc_region_stats(&stats) && !stats.inflight && stats.active == 1);
    CHECK(!ipc_region_submit(c, &packet, region, page, 1));
    CHECK(packet.env.reply && packet.env.reply != first);
    CHECK(!ipc_region_stats(&stats) && stats.inflight == 1);
    CHECK(!ipc_disconnect(c));
    CHECK(ipc_packet_wait(&packet) == IPC_MSG_CLOSED);
    CHECK(ipc_region_unregister(region) == IPC_MSG_CLOSED);
    CHECK(!ipc_region_stats(&stats) && !stats.active && !stats.inflight && !stats.bytes);
    CHECK(!ipc_buffer_info(buf.handle, &view) && view.map_refs == 1 &&
            view.rights == IPC_BUFFER_READ && view.addr == buf.addr);
    CHECK(data[page - 1] == 41 && data[page] == 42);
    CHECK(!ipc_buffer_unmap(buf.handle));
    CHECK(!ipc_buffer_map(buf.handle, IPC_BUFFER_RW, &view));
    CHECK(!ipc_buffer_free(buf.handle));
    printf("memcontract: owner verified\n");
    return 0;
}

int main(void) {
    setbuf(stdout, NULL);
    sys_info_t info;
    CHECK(!sys_get_sys_info(&info) && info.page_size);
    ipc_endpoint_t ep;
    CHECK(!ipc_endpoint_create(1, &ep));
    CHECK(!ipc_advertise(ep, IPC_SERVICE_REGION));
    int parent = getpid();
    int child = fork();
    CHECK(child >= 0);
    if(!child) exit(owner(parent, info.page_size));
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && WIFEXITED(status) && !WEXITSTATUS(status));
    CHECK(!ipc_endpoint_close(ep));
    printf("memcontract: PASS\n");
    return 0;
}
