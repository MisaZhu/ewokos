/* cc -std=c99 -Wall -Wextra -Werror tests/test_touch_scale.c -o test-touch-scale */
#include "../gk-input.h"
#include "../scale.h"
#include <assert.h>

static void axis(int extent,int scale) {
    int size=logical_extent(extent,scale);
    int end=0;
    for(int x=0;x<size;x++) {
        assert(pixel_boundary(x,scale,extent)==end);
        int next=pixel_boundary(x+1,scale,extent);
        assert(next>end);
        for(int i=end;i<next;i++) assert(logical_pixel(i,scale)==x);
        end=next;
    }
    assert(end==extent);
}

static void edges(void) {
    gk_frame_t f={0};
#define FEED(state,n) gk_push(&f,(gk_record_t){state,n,0})
    assert(!FEED(0x8000,2));
    assert(!FEED(0x8109,10));
    assert(FEED(0x8100,20)==1);
    assert(f.down==513 && f.events[0].x==10 && f.events[1].x==20);
    assert(!FEED(0x8000,1) && FEED(0x8209,30)==1 && f.down==513);
    assert(!FEED(0x8000,1) && FEED(0x8300,40)==1 && f.down==512);
    assert(!FEED(0x8000,1) && FEED(0x8409,40)<0 && !f.down);
    assert(!FEED(0x8000,1) && FEED(0x8300,50)<0);
    assert(!FEED(0x8000,2) && !FEED(0x8102,1) && FEED(0x8302,2)<0 && !f.down);
    assert(!FEED(0x8000,2) && !FEED(0x8102,1) && FEED(0x8000,1)<0);
    assert(FEED(0x8103,1)==1 && f.down==8);
    assert(FEED(0x8000,11)<0 && !f.down);
    assert(!FEED(0x8000,1) && FEED(0x810a,1)<0);
#undef FEED
}

int main(void) {
    for(int s=100;s<=200;s+=50) {
        for(int i=1;i<=257;i++) axis(i,s);
        axis(1440,s); axis(2560,s); axis(16384,s);
    }
    for(int rot=0;rot<4;rot++) for(int y=0;y<11;y++) for(int x=0;x<17;x++) {
        int u=(int[]){x,10-y,16-x,y}[rot];
        int v=(int[]){y,x,10-y,16-x}[rot];
        unrotate_pixel(&u,&v,17,11,rot);
        assert(u==x && v==y);
    }
    edges();
    return 0;
}
