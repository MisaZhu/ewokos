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
