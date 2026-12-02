#ifndef PROTO_H
#define PROTO_H

#include <proto_t.h>

/* largest payload the kernel will buffer for one ipc package; bigger data
   goes through shared memory */
#define PROTO_MAX_SIZE (32*1024*1024)

void proto_init(proto_t* proto);
int32_t proto_copy(proto_t* proto, const void* data, uint32_t size);
void proto_move(proto_t* dst, proto_t* src);
void proto_clear(proto_t* proto);
void proto_release(proto_t* proto);

#endif
