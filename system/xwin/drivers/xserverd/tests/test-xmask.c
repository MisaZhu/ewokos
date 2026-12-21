/* cc -O2 -Wall -fsanitize=address,undefined tests/test-xmask.c -o /tmp/test-xmask */
#include <assert.h>
#include <stdio.h>
#include "../xmask.h"
int main(void) {
    x_mask_t m={0};
    uint32_t src[1024],dst[1024];
    for(int w=3;w<=100;w++) {
        m.valid=false;
        for(int i=0;i<w*10;i++) {
            src[i]=((unsigned)i%256)<<24;
            dst[i]=0x35234567;
        }
        frost_mask(&m,src,dst,w,10,1,1,w-2,8);
        for(int i=0;i<w*10;i++) {
            unsigned a=(unsigned)i%256;
            unsigned c=(i/w==0||i/w==9||i%w==0||i%w==w-1)?0x35:(a>=48?255:a*255/48);
            assert(dst[i]==((c<<24)|0x234567));
        }
        /* Change the glass, keep the cached silhouette. */
        for(int i=0;i<w*10;i++) dst[i]=0x88765432;
        frost_mask(&m,NULL,dst,w,10,0,0,w,10);
        for(int i=0;i<w*10;i++) {
            unsigned a=(unsigned)i%256;
            unsigned c=a>=48?255:a*255/48;
            assert(dst[i]==((c<<24)|0x765432));
            src[i]=0;
        }
        m.valid=false;
        frost_mask(&m,src,dst,w,10,0,0,w,10);
        for(int i=0;i<w*10;i++) assert(dst[i]==0x765432);
    }
    free(m.bytes);
    puts("MASK_OK");
}
