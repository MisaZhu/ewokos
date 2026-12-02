#include <proto.h>
#include <stddef.h>
#include <kstring.h>
#include <mm/kmalloc.h>

#ifdef __cplusplus
extern "C" {
#endif

void proto_init(proto_t* proto) {
    proto->data = proto->buffer;
    proto->total_size = PROTO_BUFFER;
    proto->size = 0;
    proto->pre_alloc = 0;
    proto->offset = 0;
}

/*
 * Kernel-owned packages only: the buffer is grown with kmalloc. Returns 0,
 * or -1 when the payload is over PROTO_MAX_SIZE or no memory is left; the
 * package is then valid and empty, never half written.
 */
int32_t proto_copy(proto_t* proto, const void* data, uint32_t size) {
    if(proto->total_size == 0 && proto->data == NULL) {
        proto->data = proto->buffer;
        proto->total_size = PROTO_BUFFER;
    }

    if(data == NULL)
        size = 0;

    if(proto->total_size < size) {
        if(proto->data != NULL && proto->data != proto->buffer) 
            kfree(proto->data);
        proto->data = (size <= PROTO_MAX_SIZE) ? kmalloc(size) : NULL;
        if(proto->data == NULL) {
            proto->data = proto->buffer;
            proto->total_size = PROTO_BUFFER;
            proto->size = 0;
            proto->offset = 0;
            proto->pre_alloc = false;
            return -1;
        }
        proto->total_size = size;
    }

    if(size > 0)
        memcpy(proto->data, data, size);
    proto->size = size;
    proto->offset = 0;
    proto->pre_alloc = false;
    return 0;
}

/*
 * Hand the content of src over to dst and leave src empty. A heap buffer
 * changes owner, an inline one is copied (it is at most PROTO_BUFFER bytes),
 * so this never allocates and cannot fail.
 */
void proto_move(proto_t* dst, proto_t* src) {
    if(dst == NULL || src == NULL || dst == src)
        return;
    proto_release(dst);
    if(src->data != NULL && src->data != src->buffer) {
        dst->data = src->data;
        dst->total_size = src->total_size;
        dst->size = src->size;
    }
    else if(src->data != NULL) {
        uint32_t size = (src->size <= PROTO_BUFFER) ? src->size : PROTO_BUFFER;
        memcpy(dst->buffer, src->buffer, size);
        dst->size = size;
    }
    dst->offset = src->offset;
    proto_init(src);
}

void proto_clear(proto_t* proto) {
    if(proto->total_size == 0 && proto->data == NULL) {
        proto->data = proto->buffer;
        proto->total_size = PROTO_BUFFER;
        proto->pre_alloc = 0;
    }
    proto->size = 0;
    proto->offset = 0;
}

void proto_release(proto_t* proto) {
    if(proto == NULL)
        return;
    if(!proto->pre_alloc && proto->data != NULL && proto->data != proto->buffer)
        kfree(proto->data);
    proto->size = 0;
    proto->offset = 0;
    proto->data = proto->buffer;
    proto->total_size = PROTO_BUFFER;
    proto->pre_alloc = 0;
}

#ifdef __cplusplus
}
#endif
