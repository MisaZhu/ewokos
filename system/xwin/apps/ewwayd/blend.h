#pragma once
#include <stdint.h>

static inline uint32_t over(uint32_t src,uint32_t dst) {
    unsigned inv=255-(src>>24);
    if(!inv) return src;
    uint32_t out=0xff000000;
    for(int shift=0;shift<24;shift+=8) {
        unsigned value=((src>>shift)&255)+(((dst>>shift)&255)*inv+127)/255;
        out|=(value>255 ? 255:value)<<shift;
    }
    return out;
}

#if defined(EW_P10_NEON) && defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
/* Round x/255 exactly for 0..65025. Max intermediate = 65407. */
static inline uint8x8_t blend_channel(uint8x8_t s,uint8x8_t d,uint8x8_t inv) {
    uint16x8_t t=vmlal_u8(vdupq_n_u16(128),d,inv);
    return vqadd_u8(s,vshrn_n_u16(vsraq_n_u16(t,t,8),8));
}
#endif

static inline void blend_row(uint32_t *dst,const uint32_t *src,int count) {
#if defined(EW_P10_NEON) && defined(__aarch64__) && defined(__ARM_NEON) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    for(;count>=8;count-=8,src+=8,dst+=8) {
        uint8x8x4_t s=vld4_u8((const uint8_t *)src);
        uint8x8x4_t d=vld4_u8((const uint8_t *)dst);
        uint8x8_t inv=vmvn_u8(s.val[3]);
        for(int k=0;k<3;k++) d.val[k]=blend_channel(s.val[k],d.val[k],inv);
        d.val[3]=vdup_n_u8(255);
        vst4_u8((uint8_t *)dst,d);
    }
#endif
    for(int i=0;i<count;i++) dst[i]=over(src[i],dst[i]);
}
