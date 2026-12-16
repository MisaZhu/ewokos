#include <ewoksys/ipc_buffer.h>
#include <ewoksys/proc.h>
#include <ewoksys/sys.h>
#include <ewoksys/syscall.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(expr) do { if(!(expr)) { \
    printf("buftest: FAIL line %d: %s\n", __LINE__, #expr); return 1; \
} } while(0)

/* Use a checked syscall copyout to probe access without taking a fault. */
static int probe(ipc_mem_t id, ewokos_addr_t addr) {
    return (int)syscall3(SYS_IPC_MSG, EWOK_MB_BUFFER_INFO, id, addr);
}

static void* thread_view(void* arg) {
    ipc_buffer_t* owner = arg;
    ipc_buffer_t view;
    if(ipc_buffer_map(owner->handle, IPC_BUFFER_RW, &view) == 0 &&
            view.addr == owner->addr && view.map_refs == 2) {
        ((unsigned char*)view.addr)[0] = 42;
        ipc_buffer_unmap(view.handle);
    }
    return NULL;
}

static int mapping(uint32_t page) {
    ipc_buffer_t buf, view;
    CHECK(ipc_buffer_alloc(0, &buf) == IPC_MSG_INVALID);
    CHECK(ipc_buffer_alloc((size_t)-1, &buf) == IPC_MSG_INVALID);
    CHECK(ipc_buffer_alloc(1, NULL) == IPC_MSG_INVALID);
    CHECK(ipc_buffer_alloc(page * 2 + 1, &buf) == 0);
    CHECK(buf.size == page * 2 + 1 && buf.capacity == page * 3);
    CHECK(buf.handle && buf.map_refs == 1 && buf.rights == IPC_BUFFER_RW);
    ewokos_addr_t base = (ewokos_addr_t)buf.addr;
    CHECK(base && base % page == 0);
    unsigned char* bytes = buf.addr;
    for(unsigned i = 0; i < buf.capacity; i++)
        CHECK(bytes[i] == 0);
    CHECK(probe(buf.handle, base) == 0);
    bytes[page] = 0x23;
    bytes[page * 2] = 0x45;

    pthread_t thread;
    CHECK(pthread_create(&thread, NULL, thread_view, &buf) == 0);
    CHECK(pthread_join(thread, NULL) == 0 && bytes[0] == 42);
    CHECK(ipc_buffer_map(buf.handle, IPC_BUFFER_RW, &view) == 0);
    CHECK(view.addr == buf.addr && view.map_refs == 2);
    CHECK(ipc_buffer_free(buf.handle) == IPC_MSG_BUSY);
    CHECK(ipc_buffer_map(buf.handle, IPC_BUFFER_READ, &view) == IPC_MSG_BUSY);
    CHECK(ipc_buffer_unmap(buf.handle) == 0);
    CHECK(ipc_buffer_unmap(buf.handle) == 0);
    CHECK(ipc_buffer_unmap(buf.handle) == IPC_MSG_INVALID);
    CHECK(ipc_buffer_info(buf.handle, &view) == 0 && !view.addr && !view.map_refs && !view.rights);
    CHECK(probe(buf.handle, base) == IPC_MSG_INVALID);
    CHECK(ipc_buffer_map(buf.handle, IPC_BUFFER_WRITE, &view) == IPC_MSG_INVALID);

    /* mmap must skip the reservation even with zero live views. */
    ewokos_addr_t anon = syscall2(SYS_MMAP_ANON, EWOK_MMAP_ANON_ALIGN,
            EWOK_PROT_READ | EWOK_PROT_WRITE);
    CHECK(anon && (anon < base || anon >= base + buf.capacity));
    *(volatile unsigned char*)anon = 88;
    CHECK(ipc_buffer_map(buf.handle, IPC_BUFFER_READ, &view) == 0);
    CHECK(view.addr == buf.addr && view.rights == IPC_BUFFER_READ);
    CHECK(bytes[0] == 42 && bytes[page] == 0x23 && bytes[page * 2] == 0x45);
    CHECK(probe(buf.handle, base) == IPC_MSG_INVALID);
    CHECK((int)syscall3(SYS_MPROTECT, base, page, EWOK_PROT_READ | EWOK_PROT_WRITE) < 0);
    CHECK((int)syscall2(SYS_MUNMAP, base + page, page) < 0);
    CHECK((int)syscall2(SYS_MEM_UNMAP, base, page) < 0);
    CHECK(ipc_buffer_unmap(buf.handle) == 0);
    CHECK(ipc_buffer_map(buf.handle, IPC_BUFFER_RW, &view) == 0);
    CHECK(bytes[page] == 0x23 && *(volatile unsigned char*)anon == 88);

    int child = fork();
    CHECK(child >= 0);
    if(!child) {
        CHECK(*(volatile unsigned char*)anon == 88);
        CHECK(ipc_buffer_info(buf.handle, &view) == IPC_MSG_CLOSED);
        CHECK(ipc_buffer_free(buf.handle) == IPC_MSG_CLOSED);
        CHECK(ipc_buffer_map(buf.handle, IPC_BUFFER_RW, &view) == IPC_MSG_CLOSED);
        CHECK(ipc_buffer_alloc(page, &view) == 0);
        CHECK(view.handle != buf.handle && *(unsigned char*)view.addr == 0);
        /* Leave a live mapping and an unmapped object for exec cleanup. */
        char cmd[80];
        snprintf(cmd, sizeof(cmd), "/bin/buftest %u", view.handle);
        CHECK(ipc_buffer_alloc(page, &buf) == 0);
        CHECK(ipc_buffer_unmap(buf.handle) == 0);
        proc_exec(cmd);
        return 1;
    }
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(bytes[0] == 42 && bytes[page * 2] == 0x45);
    CHECK((int)syscall2(SYS_MUNMAP, anon, EWOK_MMAP_ANON_ALIGN) == 0);
    CHECK(ipc_buffer_free(buf.handle) == 0);
    CHECK(ipc_buffer_free(buf.handle) == IPC_MSG_CLOSED);
    CHECK(ipc_buffer_alloc(page * 2 + 1, &view) == 0);
    CHECK(view.handle != buf.handle);
    bytes = view.addr;
    for(unsigned i = 0; i < view.capacity; i++)
        CHECK(bytes[i] == 0);
    CHECK(ipc_buffer_unmap(view.handle) == 0);
    CHECK(ipc_buffer_free(view.handle) == 0);
    return 0;
}

static int quota(void) {
    ipc_buffer_t list[IPC_BUFFER_MAX_COUNT], extra;
    for(unsigned i = 0; i < IPC_BUFFER_MAX_COUNT; i++)
        CHECK(ipc_buffer_alloc(1, &list[i]) == 0);
    CHECK(ipc_buffer_alloc(1, &extra) == IPC_MSG_LIMIT);
    for(unsigned i = 0; i < IPC_BUFFER_MAX_COUNT; i++)
        CHECK(ipc_buffer_free(list[i].handle) == 0);
    CHECK(ipc_buffer_alloc(1, &extra) == 0);
    CHECK(ipc_buffer_free(extra.handle) == 0);
    return 0;
}

static int byte_quota(void) {
    sys_state_t state;
    CHECK((int)syscall1(SYS_GET_SYS_STATE, (ewokos_addr_t)&state) == 0);
    if(state.mem.free < 2u * IPC_BUFFER_MAX_BYTES) {
        printf("buftest: byte quota skipped (low free memory)\n");
        return 0;
    }
    ipc_buffer_t objects[IPC_BUFFER_MAX_BYTES / IPC_BUFFER_MAX_SIZE], extra;
    unsigned count = sizeof(objects) / sizeof(objects[0]);
    /* Each request is one byte short of a full allocation. Unmapped
     * objects still own the page-rounded amount of physical memory. */
    for(unsigned i = 0; i < count; i++) {
        CHECK(ipc_buffer_alloc(IPC_BUFFER_MAX_SIZE - 1, &objects[i]) == 0);
        CHECK(ipc_buffer_unmap(objects[i].handle) == 0);
    }
    CHECK(ipc_buffer_alloc(1, &extra) == IPC_MSG_LIMIT);
    for(unsigned i = 0; i < count; i++)
        CHECK(ipc_buffer_free(objects[i].handle) == 0);
    CHECK(ipc_buffer_alloc(1, &extra) == 0);
    CHECK(ipc_buffer_free(extra.handle) == 0);
    printf("buftest: byte quota PASS\n");
    return 0;
}

int main(int argc, char** argv) {
    setbuf(stdout, NULL);
    if(argc == 2) {
        ipc_buffer_t b;
        CHECK(ipc_buffer_info((ipc_mem_t)atoi(argv[1]), &b) == IPC_MSG_CLOSED);
        CHECK(quota() == 0);
        CHECK(ipc_buffer_alloc(65537, &b) == 0); /* exit with a live object */
        return 0;
    }
    sys_info_t info;
    CHECK(sys_get_sys_info(&info) == 0 && info.page_size);
    CHECK(mapping(info.page_size) == 0);
    CHECK(quota() == 0);
    CHECK(byte_quota() == 0);
    printf("buftest: PASS (%u-byte pages)\n", info.page_size);
    return 0;
}
