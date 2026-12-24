#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

/* The coverage plane is CPU-private, not a DMA alias. It is independent of
 * the glass RGB: changing pixels below the sprite does not change its mask. */
typedef struct {
    uint8_t* bytes;
    int width, height;
    bool valid;
} x_mask_t;

static inline uint8_t frost_coverage(uint32_t argb) {
    unsigned a=argb>>24;
    return a>=48 ? 255 : a*255/48;
}

static inline void frost_extract(const uint32_t* src, uint8_t* out, int count) {
    int i=0;
#if defined(__aarch64__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    /* Load a contiguous cache line, narrow to its 16 alpha bytes, and
       handle whole opaque/transparent blocks without per-pixel NC reads. */
    for(; i<=count-16; i+=16) {
        uint8x16_t a=vld4q_u8((const uint8_t*)(src+i)).val[3];
        if(vminvq_u8(a)>=48) vst1q_u8(out+i,vdupq_n_u8(255));
        else if(!vmaxvq_u8(a)) vst1q_u8(out+i,a);
        else {
            /* min(alpha,48)*255/48 = min(alpha,48)*85/16, exactly. */
            a=vminq_u8(a,vdupq_n_u8(48));
            uint8x8_t m=vdup_n_u8(85);
            uint16x8_t lo=vmull_u8(vget_low_u8(a),m);
            uint16x8_t hi=vmull_u8(vget_high_u8(a),m);
            vst1q_u8(out+i,vcombine_u8(vshrn_n_u16(lo,4),vshrn_n_u16(hi,4)));
        }
    }
#endif
    for(;i<count;i++) out[i]=frost_coverage(src[i]);
}

static inline void frost_write(uint32_t* dst, const uint8_t* mask, int n) {
    /* Byte stores to normal non-cacheable SHM. Never read the just-blurred
       RGB back across the bus to change a single alpha byte. */
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    volatile uint8_t* a=(uint8_t*)dst;
#else
    volatile uint8_t* a=(uint8_t*)dst+3;
#endif
    for(int i=0;i<n;i++) a[4*i]=mask[i];
}

static inline void frost_mask(x_mask_t* mask, const uint32_t* src, uint32_t* dst,
        int w, int h, int left, int top, int width, int height) {
    if(mask->width!=w || mask->height!=h) {
        free(mask->bytes);
        *mask=(x_mask_t){.width=w,.height=h};
    }
    if(!mask->bytes && (int64_t)w*h<=4*1024*1024)
        mask->bytes=malloc((size_t)w*h);
    if(mask->bytes && !mask->valid) {
        frost_extract(src,mask->bytes,w*h);
        mask->valid=true;
    }
    for(int y=top;y<top+height;y++) {
        size_t start=(size_t)y*w+left;
        if(mask->bytes) frost_write(dst+start,mask->bytes+start,width);
        else {
            /* Keep exact clipping and AA on allocation failure. */
            uint8_t block[128];
            for(int i=0;i<width;i+=128) {
                int n=width-i<128 ? width-i : 128;
                frost_extract(src+start+i,block,n);
                frost_write(dst+start+i,block,n);
            }
        }
    }
}
