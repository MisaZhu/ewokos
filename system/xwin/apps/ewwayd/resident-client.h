#pragma once
#include "resident-api.h"
#include <ewoksys/proc.h>
#include <ewoksys/ipc_msg.h>
#include <ewoksys/ipc_buffer.h>
#include <ewoksys/klog.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>

/* A blocking loan is the only entry to the shell role. The compositor
 * authenticates every envelope and wakes us only for an updated snapshot
 * or a keepalive. There is no ambient panel connection in ordinary apps. */
static inline int resident_client(int argc,char **argv,
        int (*render)(const resident_state_t *,resident_frame_t *)) {
    if(argc!=5) return 2;
    int parent=atoi(argv[3]);
    unsigned uuid=strtoul(argv[4],NULL,10);
    if(parent<=1 || !uuid || parent!=getppid() || !proc_check_uuid(parent,uuid))
        return 2;
    ipc_conn_t conn;
    ipc_buffer_t mem;
    if(ipc_connect(argv[2],&conn) || ipc_buffer_alloc(sizeof(resident_page_t),&mem)) {
        klog("P15_CLIENT_LINK_FAILED\n");
        return 2;
    }
    resident_page_t *page=mem.addr;
    memset(page,0,sizeof(*page));
    int status=0;
    for(;;) {
        ewokos_addr_t result=0;
        if(ipc_lend_mut(conn,RS_MAGIC,mem.handle,0,&result) || !result) break;
        if(page->state.epoch==page->frame.epoch) continue;
        resident_frame_t *frame=&page->frame;
        frame->epoch=page->state.epoch;
        frame->modules=page->state.modules;
        frame->count=0;
        if(render(&page->state,frame) || frame->count>RS_COMMANDS) {
            klog("P15_CLIENT_RENDER_FAILED\n");
            status=1;
            break;
        }
    }
    ipc_buffer_free(mem.handle);
    ipc_disconnect(conn);
    return status;
}
