#include <ewoksys/ipc_router.h>
/*
 * vfsd.c - virtual file system server: global state init and main loop.
 * See vfsd.h for the module layout and the concurrency model.
 */
#include "vfsd.h"

pthread_rwlock_t _vfs_lock;

static void vfsd_init(void) {
    uint32_t i;
    for(i = 0; i<FS_MOUNT_MAX; i++) {
        memset(&_vfs_mounts[i], 0, sizeof(mount_t));
    }

    sys_info_t sysinfo;
    sys_get_sys_info(&sysinfo);
    _max_proc_table_num = sysinfo.max_task_num;
    _proc_fds_table = (proc_fds_t*)malloc(_max_proc_table_num*sizeof(proc_fds_t));
    if(_proc_fds_table == NULL)
        _max_proc_table_num = 0;   /* boot OOM: every handler's pid bounds
                                    * check then rejects; never index NULL */

    for(i = 0; i<_max_proc_table_num; i++) {
        memset(&_proc_fds_table[i], 0, sizeof(proc_fds_t));
    }

    queue_init(&_zombie_tasks);
    pthread_mutex_init(&_driver_async_worker.lock, NULL);
    pthread_rwlock_init(&_vfs_lock, NULL);
    _nodes_hash = hashmap_new(0);
    if(_nodes_hash != NULL) {
        _vfs_root = vfsd_new_node();
        if(_vfs_root != NULL)
            strcpy(_vfs_root->fsinfo.name, "/");
    }
}

/* Keep namespace resolution and permissions in vfsd. The packet carries
 * only the node identity and a bounded, caller-owned output loan. */
static ipc_endpoint_t listing;

static void* list_loop(void* unused) {
    (void)unused;
    ipc_packet_t pkt;
    for(;;) {
        int rc = ipc_packet_receive(listing, &pkt);
        if(rc == IPC_MSG_CLOSED) break;
        if(rc) { usleep(1000); continue; }
        ipc_io_header_t h;
        ipc_borrow_view_t view;
        pkt.result = -1;
        if(pkt.env.msg.opcode == IPC_IO_LIST && pkt.length == sizeof(h) &&
                !ipc_borrow_view(&pkt.env, &view) && view.rights == IPC_BUFFER_RW) {
            memcpy(&h, pkt.data, sizeof(h));
            if(h.size == view.size) {
                uint32_t n;
                fsinfo_t* kids = vfs_authorized_kids(pkt.env.sender_pid, h.info.node, &n);
                if(n > view.size / sizeof(*kids)) pkt.result = IPC_IO_OVERFLOW;
                else if(!n || kids) {
                    pkt.result = n * sizeof(*kids);
                    if(n) memcpy(view.addr, kids, pkt.result);
                }
                free(kids);
            }
        }
        ipc_packet_reply(&pkt);
    }
    return NULL;
}

static void start_listing(void) {
    pthread_t thread;
    if(ipc_endpoint_create(16, &listing)) return;
    if(ipc_advertise(listing, IPC_IO_LIST | IPC_IO_BORROW) ||
            pthread_create(&thread, NULL, list_loop, NULL))
        ipc_endpoint_close(listing);
    else pthread_detach(thread);
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    if(ipc_serv_reg(IPC_SERV_VFS) != 0) {
        klog("reg vfs ipc_serv error!\n");
        return -1;
    }

    vfsd_init();
    start_driver_async_worker();
    /*
     * IPC_MULTI_TASK: every request is served by its own kernel-spawned
     * worker thread inside this proc; all shared state is guarded by
     * _vfs_lock (see the lock rules in vfsd.h).
     */
    ipc_serv_run(handle, clear_pending_zombies, NULL, IPC_MULTI_TASK);
    start_listing();

    while(true) {
        /*
         * ipc service main processes do not truly sleep in SYS_USLEEP;
         * the kernel only schedules away once and may run them again
         * immediately. Keep vfsd parked with a real block instead of a
         * yield loop so it cannot burn CPU while its service threads do
         * the actual work.
         */
        proc_block();
    }

    free(_proc_fds_table);
    return 0;
}
