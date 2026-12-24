#pragma once
#include <font/wl_fonts.h>

/* A malformed or clipped sequence consumes at least one byte and never
 * reads past the terminating NUL. Titles originate in client requests. */
static inline unsigned next_codepoint(const char **text) {
    const unsigned char *s=(const unsigned char *)*text;
    unsigned c=*s++;
    ++*text;
    if(c<128) return c>=32 && c!=127 ? c:'?';
    if(c<0xc2 || c>0xf4) return '?';
    unsigned n=c<0xe0 ? 1:c<0xf0 ? 2:3;
    if((c==0xe0 && *s<0xa0) || (c==0xed && *s>=0xa0) ||
       (c==0xf0 && *s<0x90) || (c==0xf4 && *s>=0x90)) return '?';
    c&=0x3f>>n;
    while(n--) {
        if((*s&0xc0)!=0x80) return '?';
        c=(c<<6)|(*s++&63);
    }
    *text=(const char *)s;
    return c;
}

/* graph_draw_unicode_font adds each face's 26.6 ascender to y.
 * Match its integer rounding before subtracting. Shell and Notes keep
 * their faces for the process lifetime, so cache one shift per pair/size. */
static inline int baseline_shift(font_t *latin,font_t *face,unsigned size) {
    if(!latin || !face || latin==face) return 0;
    enum { CAPACITY=16 };
    static struct { int latin,face; unsigned size; int shift; } cache[CAPACITY];
    static unsigned next;
    for(unsigned i=0;i<CAPACITY;i++) {
        if(cache[i].size==size && cache[i].latin==latin->id && cache[i].face==face->id)
            return cache[i].shift;
    }
    face_info_t a,b;
    int shift=0;
    if(!font_get_face(latin,size,&a) && !font_get_face(face,size,&b) &&
       a.ascender>0 && b.ascender>0)
        shift=a.ascender/64-b.ascender/64;
    unsigned i=next++%CAPACITY;
    cache[i].latin=latin->id;
    cache[i].face=face->id;
    cache[i].size=size;
    cache[i].shift=shift;
    return shift;
}
