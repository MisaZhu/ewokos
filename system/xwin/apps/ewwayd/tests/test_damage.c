/* cc -std=c99 -Wall -Werror test_damage.c -o /tmp/test_damage */
#include <assert.h>
#include <limits.h>
typedef struct { int x,y,w,h; } grect_t;
#include "../damage.h"

int main(void) {
    damage_t d={0};
    damage_add(&d,(grect_t){INT_MAX,0,INT_MAX,INT_MAX},640,480);
    damage_add(&d,(grect_t){INT_MIN,0,INT_MAX,INT_MAX},640,480);
    damage_add(&d,(grect_t){0,0,-1,1},640,480);
    assert(!d.n);
    damage_add(&d,(grect_t){-25,-25,75,75},640,480);
    damage_add(&d,(grect_t){590,430,INT_MAX,INT_MAX},640,480);
    assert(d.n==2 && !d.full);
    assert(d.rect[0].w*d.rect[0].h+d.rect[1].w*d.rect[1].h==5000);
    damage_add(&d,(grect_t){49,49,542,382},640,480);
    assert(d.full);
    d=(damage_t){0};
    for(int i=0;i<20;i++) damage_add(&d,(grect_t){3*i,0,1,1},640,480);
    damage_expand(&d,640,480);
    assert(d.full && d.n==1 && d.rect[0].w==640 && d.rect[0].h==480);
    return 0;
}
