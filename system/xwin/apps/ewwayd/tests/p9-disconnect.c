/* Link only in the disposable QEMU image with --wrap=shell_key. */
#include "../state.h"
#include <ewoksys/proc.h>

int __real_shell_key(unsigned code,int down,unsigned mods);
int __wrap_shell_key(unsigned code,int down,unsigned mods) {
    if(code==87 && down && (mods&12)==12) {
        unsigned sockets=0,windows=0,pools=0,bytes=0,images=0,fds=0,buffers=0;
        for(unsigned i=0;i<LINKS;i++) {
            connection_t *c=&links[i];
            if(c->fd<0) continue;
            sockets++;
            fds+=1+c->nfd+(c->received>=0);
            for(unsigned j=0;j<POOLS;j++) if(c->pools[j].data) {
                pools++;
                bytes+=c->pools[j].size;
            }
            for(unsigned j=0;j<BUFFERS;j++) buffers+=!!c->buffers[j].id;
        }
        for(unsigned i=0;i<CLIENTS;i++) {
            connection_t *c=&clients[i];
            windows+=!!c->owner;
            if(c->pixels || c->sprite) images+=4*c->peer.w*c->peer.h;
            if(c->popup.pixels) images+=4*c->popup.w*c->popup.h;
            if(c->map.raw) images+=4*c->map.w*c->map.h;
            if(c->popup.map.raw) images+=4*c->popup.map.w*c->popup.map.h;
        }
        procinfo_t me;
        if(!proc_info(getpid(),&me))
            klog("P10_MEMORY heap=%llu shm=%llu\n",(unsigned long long)me.heap_size,
                 (unsigned long long)me.shm_size);
        klog("P9_USAGE connections=%u windows=%u fds=%u pools=%u maps=%u buffers=%u snapshots=%u\n",
             sockets,windows,fds,pools,bytes,buffers,images);
        return 1;
    }
    if(code==88 && down && (mods&12)==12 && focus && focus->conn->owner->app>=8) {
        connection_t *link=focus->conn->owner;
        klog("P9_DISCONNECT app=%u pid=%u uuid=%u\n",link->app-1,link->app_pid,link->app_uuid);
        link->peer.failed=1;
        return 1;
    }
    return __real_shell_key(code,down,mods);
}
