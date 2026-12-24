/* Host regression: cc -std=c11 -Wall -Wextra -Werror tests/p14-split.c -o /tmp/p14-split */
#include <assert.h>
#include <stdio.h>
#include <string.h>
enum { CLIENTS=32 };
#include "../split.h"

static split_tree_t t;

static void verify(int n,box_t area) {
    t.count=0;
    split_build(&t,0,n,area,0);
    assert(t.count<n);
    for(int i=0;i<n;i++) {
        box_t b=t.boxes[i];
        assert(b.w>=t.minimum[i].w && b.h>=t.minimum[i].h);
        assert(b.x>=area.x && b.y>=area.y && b.x+b.w<=area.x+area.w && b.y+b.h<=area.y+area.h);
        assert(t.group[i]<=i && t.limit[i]>i && t.group[i]>=0 && t.limit[i]<=n);
        for(int j=0;j<i;j++) {
            box_t other=t.boxes[j];
            if(t.group[i]==t.group[j]) {
                assert(!memcmp(&b,&other,sizeof(b)));
                assert(t.limit[i]==t.limit[j]);
            } else assert(b.x+b.w+t.gap<=other.x || b.y+b.h+t.gap<=other.y ||
                          other.x+other.w+t.gap<=b.x || other.y+other.h+t.gap<=b.y);
        }
    }
    for(int i=0;i<t.count;i++) {
        branch_t b=t.branches[i];
        assert(b.lo<=b.at && b.at<=b.hi);
        assert(b.start<b.cut && b.cut<b.end && b.end<=n);
        for(int j=0;j<i;j++) assert(t.branches[j].cut!=b.cut);
    }
}

int main(void) {
    for(int scale=100;scale<=200;scale+=50) {
        box_t panel={0,48*scale/100,2560,1440-136*scale/100};
        t.gap=12*scale/100;
        for(int i=0;i<CLIENTS;i++) t.minimum[i]=(minimum_t){360*scale/100,264*scale/100};
        t.smart=1;
        verify(1,panel);
        assert(!t.count);
        verify(2,panel);
        assert(t.count==1 && t.boxes[1].x==1280+t.gap/2);
        verify(3,panel);
        assert(t.count==2 && t.boxes[0].h==panel.h && t.boxes[1].x==t.boxes[2].x);
        verify(4,panel);
        assert(t.count==3 && t.boxes[0].x==t.boxes[1].x && t.boxes[0].y==t.boxes[2].y);
        verify(2,(box_t){101,55,t.minimum[0].w*2+t.gap-1,t.minimum[0].h});
        assert(t.count==0 && t.limit[0]==2);
        for(int policy=0;policy<2;policy++) {
            t.smart=policy;
            for(int n=CLIENTS;n>=1;n--) {
                for(int ratio=100;ratio<=900;ratio+=40) {
                    for(int i=0;i<n;i++) t.ratio[i]=(i&1) ? ratio:1000-ratio;
                    verify(n,panel);
                    verify(n,(box_t){740,132,1371,887});
                }
            }
        }
        memset(&t,0,sizeof(t));
    }
    puts("PASS smart, recursive, min-size grouping, ratio limits, non-overlap, 1..32 leaves at 100/150/200%");
}
