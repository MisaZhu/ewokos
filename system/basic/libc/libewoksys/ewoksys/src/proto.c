#include <ewoksys/proto.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ALIGN_UP(x, alignment) (((x) + alignment - 1) & ~(alignment - 1))
#define PROTO_ITEM_MAX 0x3fffffffu
static proto_factor_t _proto_factor;

inline static proto_factor_t* proto_init_data(proto_t* proto, void* data, uint32_t size) {
    if(data != NULL) {
        proto->data = data;
        proto->size = size;
        proto->total_size = size;
        proto->pre_alloc = 1;
    }
    else {
        proto->data = proto->buffer;
        proto->total_size = PROTO_BUFFER;
        proto->size = 0;
        proto->pre_alloc = 0;
    }
    proto->offset = 0;
    return &_proto_factor;
}

inline static proto_factor_t* proto_reserve(proto_t* proto, uint32_t size) {
    if(size <= PROTO_BUFFER) {
        proto->data = proto->buffer;
        proto->total_size = PROTO_BUFFER;
    }
    else {
        proto->data = malloc(size);
        proto->total_size = size;
        if(proto->data == NULL) {
            /* never leave a NULL buffer behind a non-zero capacity */
            proto->data = proto->buffer;
            proto->total_size = PROTO_BUFFER;
        }
    }

    proto->size = 0;
    proto->offset = 0;
    proto->pre_alloc = 0;
    return &_proto_factor;
}

inline static proto_factor_t* proto_init(proto_t* proto) {
    return proto_init_data(proto, NULL, 0);
}

inline static proto_factor_t* proto_copy(proto_t* proto, const void* data, uint32_t size) {
    void* new_data;
    if(proto->pre_alloc || proto->total_size < size) {
        if(!proto->pre_alloc && 
                proto->data != NULL &&
                proto->data != proto->buffer)
            free(proto->data);

        proto->total_size = PROTO_BUFFER;
        if(proto->total_size < size) {
            new_data = malloc(size);
            if(new_data == NULL) {
                proto->data = proto->buffer;
                proto->total_size = PROTO_BUFFER;
                proto->size = 0;
                proto->offset = 0;
                proto->pre_alloc = false;
                return &_proto_factor;
            }
            proto->data = new_data;
            proto->total_size = size;
        }
        else
            proto->data = proto->buffer;
    }

    memcpy(proto->data, data, size);
    proto->size = size;
    proto->offset = 0;
    proto->pre_alloc = false;
    return &_proto_factor;
}

inline static proto_factor_t* proto_add(proto_t* proto, const void* item, uint32_t size) {
    uint32_t osize = size;
    void* new_data;
    /* keep the size arithmetic below from wrapping around */
    if(osize > PROTO_ITEM_MAX || proto->size > PROTO_ITEM_MAX)
        return &_proto_factor;
    size = ALIGN_UP(osize, 4);
    uint32_t new_size = proto->size + size + 4;
    char* p = (char*)proto->data;
    if(proto->total_size < new_size) { 
        if(proto->pre_alloc)
            return &_proto_factor;
        new_size +=  PROTO_BUFFER;
        if(proto->data == proto->buffer) {
            new_data = malloc(new_size);
            if(new_data == NULL)
                return &_proto_factor;
            memcpy(new_data, proto->data, proto->size);
            proto->data = new_data;
        }
        else {
            new_data = realloc(proto->data, new_size);
            if(new_data == NULL)
                return &_proto_factor;
            proto->data = new_data;
        }
        proto->total_size = new_size;
        p = (char*)proto->data;
    } 
    memcpy(p+proto->size, &osize, 4);
    if(osize > 0 && item != NULL) {
        memcpy(p+proto->size+4, item, osize);
    }
    proto->size += (size + 4);
    return &_proto_factor;
}

inline static proto_factor_t* proto_add_int64(proto_t* proto, int64_t v) {
    proto_add(proto, (void*)&v, sizeof(v));
    return &_proto_factor;
}

inline static proto_factor_t* proto_add_int(proto_t* proto, int32_t v) {
    /* 'int' factors always travel as a fixed 32-bit word so the wire format is
     * identical on 32-bit and 64-bit targets. Address/handle values must use
     * the addr factor (adda/proto_read_addr) which keeps ewokos_addr_t width. */
    proto_add(proto, (void*)&v, sizeof(v));
    return &_proto_factor;
}

inline static proto_factor_t* proto_add_addr(proto_t* proto, ewokos_addr_t v) {
    proto_add(proto, (void*)&v, sizeof(v));
    return &_proto_factor;
}

inline static proto_factor_t* proto_add_str(proto_t* proto, const char* v) {
    if(v == NULL)
        v = "";
    proto_add(proto, (void*)v, strlen(v)+1);
    return &_proto_factor;
}

inline static proto_factor_t* proto_clear(proto_t* proto) {
    proto->size = 0;
    proto->offset = 0;
    if(!proto->pre_alloc && proto->data != NULL && proto->data != proto->buffer)
        free(proto->data);
    proto->data = proto->buffer;
    proto->total_size = PROTO_BUFFER;
    proto->pre_alloc = false;
    return &_proto_factor;
}

inline static proto_factor_t* proto_format(proto_t* proto, const char* fmt, ... ) {
    proto_init(proto);
    va_list args;
    va_start(args, 0);
    uint32_t i=0;
    while(true) {
        char c = fmt[i++];
        if(c == ',' || c == ' ')
            continue;
        if(c == 0)
            break;

        if(c == 's') {
            const char* v = va_arg(args, const char*);
            PF->adds(proto, v);
        }
        else if(c == 'i') {
            int32_t v = va_arg(args, int32_t);
            PF->addi(proto, v);
        }
        else if(c == 'I') {
            int64_t v = va_arg(args, int64_t);
            PF->addi64(proto, v);
        }
        else if(c == 'a') {
            ewokos_addr_t v = va_arg(args, ewokos_addr_t);
            PF->adda(proto, v);
        }
        else if(c == 'm') {
            void* v0 = va_arg(args, void*);
            int v1 = va_arg(args, int);
            PF->add(proto, v0, v1);
        }
    }
    va_end(args);
    return &_proto_factor;
}

inline proto_factor_t* get_proto_factor() {
    _proto_factor.init_data = proto_init_data;
    _proto_factor.init = proto_init;
    _proto_factor.reserve = proto_reserve;
    _proto_factor.copy = proto_copy;
    _proto_factor.clear = proto_clear;
    _proto_factor.add = proto_add;
    _proto_factor.addi = proto_add_int;
    _proto_factor.addi64 = proto_add_int64;
    _proto_factor.adda = proto_add_addr;
    _proto_factor.adds = proto_add_str;
    _proto_factor.format = proto_format;
    return &_proto_factor;
}

inline proto_t* proto_new(void* data, uint32_t size) {
    proto_t* ret = (proto_t*)malloc(sizeof(proto_t));
    if(ret == NULL)
        return NULL;
    proto_init_data(ret, data, size);
    return ret;
}

inline void proto_reset(proto_t* proto) {
    proto->offset = 0;
}

inline void* proto_read(proto_t* proto, int32_t *size) {
    if(size != NULL)
        *size = 0;
    if(proto->data == NULL || proto->size == 0 ||
            proto->offset >= proto->size)
        return NULL;
    char* p = ((char*)proto->data) + proto->offset;

    /*
     * The package may come from another process. An item whose length field
     * does not fit in what is left of the package is not an item: the reading
     * ends there, so the caller sees a missing item and never a pointer or a
     * length that reaches past the package.
     */
    uint32_t remain = proto->size - proto->offset;
    uint32_t sz = 0;
    if(remain >= 4)
        memcpy(&sz, p, 4);
    if(remain < 4 || sz > PROTO_ITEM_MAX || sz > remain - 4) {
        proto->offset = proto->size;
        return NULL;
    }

    uint32_t offsz = ALIGN_UP(sz, 4);
    if(offsz > remain - 4) //last item without its padding
        offsz = remain - 4;
    proto->offset += (4 + offsz);
    if(size != NULL)
        *size = (int32_t)sz;

    if(sz == 0)
        return NULL;
    return p+4;
}

inline int32_t proto_read_to(proto_t* proto, void* to, int32_t size) {
    int32_t sz;
    void *p = proto_read(proto, &sz);
    if(sz > size)
        sz = size;
    if(to == NULL || p == NULL || sz <= 0)
        return 0;
        
    memcpy(to, p, sz);
    return sz;
}

/* a number item shorter than asked for reads as its low bytes, zero extended */
static inline void proto_read_num(proto_t* proto, void* v, int32_t size) {
    int32_t sz;
    void *p = proto_read(proto, &sz);
    if(p == NULL)
        return;
    memcpy(v, p, sz < size ? sz : size);
}

inline int32_t proto_read_proto(proto_t* proto, proto_t* to) {
    int32_t sz;
    void *p = proto_read(proto, &sz);
    if(p == NULL || sz == 0)
        return -1;
    proto_copy(to, p, sz);
    return 0;
}

inline int32_t proto_read_int(proto_t* proto) {
    int32_t v = 0;
    proto_read_num(proto, &v, sizeof(v));
    return v;
}

inline int64_t proto_read_int64(proto_t* proto) {
    int64_t v = 0;
    proto_read_num(proto, &v, sizeof(v));
    return v;
}

inline ewokos_addr_t proto_read_addr(proto_t* proto) {
    ewokos_addr_t v = 0;
    proto_read_num(proto, &v, sizeof(v));
    return v;
}

inline const char* proto_read_str(proto_t* proto) {
    int32_t sz;
    const char* p = (const char*)proto_read(proto, &sz);
    /* a string that does not end inside its own item is not a string */
    if(p == NULL || memchr(p, 0, sz) == NULL)
        return NULL;
    return p;
}

void proto_free(proto_t* proto) {
    proto_clear(proto);
    free(proto);
}

const char* get_mem_size_desc(ewokos_addr_t size, char ret[]) {
    if(size >= (1024ULL*1024ULL)) {
        ewokos_addr_t m = size/(1024ULL*1024ULL);
        if((size % (1024ULL*1024ULL)) != 0)
            m++;
        snprintf(ret, 31, "%lluM", (unsigned long long)m);
    }
    else if(size == 0)
        snprintf(ret, 31, "0");
    else
        snprintf(ret, 31, "%lluK", (unsigned long long)(size/1024ULL));
    return ret;
}

#ifdef __cplusplus
}
#endif
