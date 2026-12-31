/*
 * vfsd.c - virtual file system server: global state init and main loop.
 * See vfsd.h for the module layout and the concurrency model.
 */
#include "vfsd.h"

pthread_rwlock_t _vfs_lock;

static void vfsd_init(void) {
    vfsd_mounts_init();

    sys_info_t sysinfo;
    sys_get_sys_info(&sysinfo);
    _max_proc_table_num = sysinfo.max_task_num;
    _proc_fds_table = (proc_fds_t*)malloc(_max_proc_table_num*sizeof(proc_fds_t));
    if(_proc_fds_table == NULL)
        _max_proc_table_num = 0;   /* boot OOM: every handler's pid bounds
                                    * check then rejects; never index NULL */

    for(uint32_t i = 0; i<_max_proc_table_num; i++) {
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
     * _vfs_lock (see the lock rules in vfsd.h). Unified entry: the scalar
     * wait-queue calls ride the register fastpath (handle_fast), everything
     * else keeps the legacy proto flow (handle).
     */
    if(ipc_serv_run_unified(handle_fast, handle, clear_pending_zombies, NULL, IPC_MULTI_TASK) != 0) {
        klog("vfsd: ipc setup refused!\n");
        return -1;
    }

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
