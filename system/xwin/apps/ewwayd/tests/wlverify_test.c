/* Host test with synthetic markers only. */
#define WLVERIFY_TEST
#include "wlverify.c"
#include <assert.h>

static uint32_t pixels[1440*900];
static view_t v={pixels,1440,900};

static void rect(int x,int y,int w,int h,uint32_t c) {
    for(int j=y;j<y+h;j++)
        for(int i=x;i<x+w;i++)
            pixels[(j+83)*v.width+i+75]=0xff000000|c;
}

int main(void) {
    counts_t c={0};
    assert(!desktop(v,DESKTOP,&c));
    rect(0,0,W,40,BAR);
    assert(!desktop(v,DESKTOP,&c));
    rect(560,715,160,72,PAPER);
    assert(desktop(v,DESKTOP,&c));
    assert(!desktop(v,MENU,&c));
    rect(12,48,296,196,PAPER);
    assert(desktop(v,MENU,&c));
    assert(!desktop(v,NOTES,&c));
    rect(242,188,560,52,0xfff1cb);
    rect(242,240,560,348,0xfffefa);
    assert(desktop(v,NOTES,&c));
    assert(!desktop(v,BOTH,&c));
    rect(598,206,320,428,0x182840);
    rect(598,330,200,220,0x2b405d);
    assert(desktop(v,CALC,&c) && desktop(v,BOTH,&c));
    rect(0,0,W,40,0);
    assert(!desktop(v,BOTH,&c));
    for(int i=0;i<3;i++) {
        for(int j=0;j<4;j++)
            rect(160*(j%2),100*(j/2),160,100,quad[i][j]);
        assert(demo(v,DEMO+i,&c));
        assert(!demo(v,DEMO+(i+1)%3,&c));
        rect(160,100,160,100,0);
        assert(!demo(v,DEMO+i,&c));
    }
    puts("wlverify markers PASS");
    return 0;
}
