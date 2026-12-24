#include <assert.h>
#include <stdio.h>
#include "../snapshot-cache.h"
typedef struct { int x,y,w,h; } grect_t;
#include "../damage.h"

static int point(grect_t r,int x,int y) {
    return x>=r.x && x<r.x+r.w && y>=r.y && y<r.y+r.h;
}
int main(void) {
    snapshot_cache_t spare={0};
    void *p=malloc(8192);
    assert(p);
    snapshot_keep(&spare,p,8192,2900);
    assert(spare.expires==4400 && !snapshot_take(&spare,4096));
    assert(snapshot_take(&spare,8192)==p && !spare.bytes && !spare.pixels);
    snapshot_keep(&spare,p,8192,3100);
    snapshot_keep(&spare,malloc(4096),4096,3400);
    assert(spare.bytes==4096 && spare.expires==4900);
    snapshot_trim(&spare);
    snapshot_keep(&spare,malloc(1),16*1024*1024+1,4000);
    assert(!spare.bytes && !spare.pixels);
    grect_t r={1,2,9,7},strips[4];
    for(int x=-2;x<14;x++) for(int y=-2;y<14;y++)
        for(int w=0;w<13;w++) for(int h=0;h<12;h++) {
            grect_t hole={x,y,w,h};
            unsigned n=background_strips(r,hole,strips);
            assert(n<=4);
            for(int j=0;j<11;j++) for(int i=0;i<12;i++) {
                int hits=0;
                for(unsigned k=0;k<n;k++) hits+=point(strips[k],i,j);
                assert(hits==(point(r,i,j) && !point(hole,i,j)));
            }
        }
    puts("PASS P20 39936 background splits, exact reuse, replacement, expiry timestamp and hard bound");
}
