#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../blend.h"

int main(void) {
    uint32_t src[259],dst[259],ref[259];
    for(unsigned a=0;a<256;a++) for(unsigned c=0;c<256;c++) {
        for(unsigned i=0;i<259;i++) {
            src[i]=(a<<24)|(c<<16)|((255-c)<<8)|((a+c)&255);
            dst[i]=ref[i]=0x010101u*(i&255);
        }
        int n=256+(a&1);
        for(int i=1;i<=n;i++) ref[i]=over(src[i],ref[i]);
        blend_row(dst+1,src+1,n);
        assert(!memcmp(dst,ref,sizeof dst));
    }
    for(int n=0;n<=33;n++) {
        for(int i=0;i<259;i++) {
            src[i]=0x11020305u*i;
            dst[i]=ref[i]=0x01070b11u*i;
        }
        for(int i=0;i<n;i++) ref[i]=over(src[i],ref[i]);
        blend_row(dst,src,n);
        assert(!memcmp(dst,ref,sizeof dst));
    }
    puts("PASS blend");
}
