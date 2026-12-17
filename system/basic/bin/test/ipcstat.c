#include <stdio.h>
#include <ewoksys/ipc_msg.h>

int main(void) {
    ipc_packet_stats_t s;
    if(ipc_packet_stats(&s))
        return 1;
    printf("ipcstat: packets since boot\nsubmitted %u received %u replies %u loans %u timeouts %u wait sleeps %u\n",
            s.submitted, s.received, s.replies, s.borrowed, s.expired, s.waits);
    return 0;
}
