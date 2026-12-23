#pragma once
#include <ewoksys/proc.h>
#include <ewoksys/kernel_tic.h>
#include "wire.h"
#include <fcntl.h>

/* Send registry, bind and a ew_text_v1 query on one stream.
 * Confirm that the responding PID/UUID is still alive in the next snapshot. */
static inline int session_query(unsigned action,int *pid,unsigned *uuid) {
    int fd=socket(AF_UNIX,SOCK_STREAM,0);
    if(fd<0) return -1;
    int rc=-1;
    if(fcntl(fd,F_SETFL,O_NONBLOCK)<0 ||
       connect(fd,(const struct sockaddr*)&endpoint,sizeof(endpoint))) goto done;
    word nonce=(word)kernel_tic_ms(0)^proc_get_uuid(getpid());
    word request[24]={1,header(1,3),2,2,0};
    unsigned n=describe(request+5,EW_TEXT);
    request[4]=header(0,n+3);
    request[5+n]=3;
    request[6+n]=3;
    request[7+n]=action ? header(3,4):header(2,3);
    request[8+n]=nonce;
    request[9+n]=action;
    int bytes=(action ? 10+n:9+n)*4;
    if(send(fd,request,bytes,MSG_DONTWAIT)!=bytes) goto done;
    word data[512];
    unsigned used=0;
    uint64_t until=kernel_tic_ms(0)+1500;
    while(kernel_tic_ms(0)<until) {
        int got=recv(fd,(char*)data+used,sizeof(data)-used,MSG_DONTWAIT);
        if(got<0 && errno==EAGAIN) { usleep(10000); continue; }
        if(got<=0) break;
        used+=got;
        while(used>=8) {
            unsigned bytes=data[1]>>16;
            if(bytes<8 || bytes>sizeof(data) || bytes%4) goto done;
            if(bytes>used) break;
            if(data[0]==3 && data[1]==header(action ? 4:3,5) && data[2]==nonce) {
                *pid=data[3];
                *uuid=data[4];
                rc=0;
                goto done;
            }
            used-=bytes;
            memmove(data,(char*)data+bytes,used);
        }
    }
done:
    close(fd);
    return rc;
}
