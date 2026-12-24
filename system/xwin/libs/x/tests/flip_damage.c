#include <assert.h>
#include <stdbool.h>
#include <limits.h>
typedef struct {int x,y,w,h;} grect_t;
typedef struct {int front_index,ws_g_shm_id,ws_g2_shm_id;} info;
typedef struct {
    bool damage_staged,damage_full,direct_frame_valid;
    int damage_ws_g_id,ws_g_shm_id,ws_g2_shm_id;
    grect_t damage_rect;
    info *xinfo;
} xwin_t;
#include "../src/flip_damage.h"

int main(void) {
    info m={0,2,3};
    xwin_t w={true,false,false,2,2,3,{10,10,20,20},&m};
    assert(!flip_can_patch(&w,100,100)); // first frame
    m.front_index=1;
    assert(flip_can_patch(&w,100,100));
    w.damage_rect=(grect_t){20,20,80,80}; // accumulated through pending paints
    assert(flip_can_patch(&w,100,100));
    m.ws_g_shm_id=4;
    assert(!flip_can_patch(&w,100,100));
    m.ws_g_shm_id=2;m.ws_g2_shm_id=5;
    assert(!flip_can_patch(&w,100,100));
    m.ws_g2_shm_id=3;
    w.direct_frame_valid=true;
    assert(!flip_can_patch(&w,100,100));
    w.direct_frame_valid=false;w.damage_full=true;
    assert(!flip_can_patch(&w,100,100));
    w.damage_full=false;w.damage_staged=false;
    assert(!flip_can_patch(&w,100,100));
    w.damage_staged=true;
    assert(!flip_can_patch(&w,99,100));
    w.damage_rect.x=INT_MAX;
    assert(!flip_can_patch(&w,100,100));
    w.damage_rect.y=-1;w.damage_rect.x=0;
    assert(!flip_can_patch(&w,100,100));
}
