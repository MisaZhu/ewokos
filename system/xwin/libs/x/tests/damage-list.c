#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <limits.h>
#include <string.h>
#define X_DAMAGE_MAX 16
#define X_DAMAGE_LIST 0x58444D31u
typedef struct {int x,y,w,h;} grect_t;
typedef struct {uint32_t version,count;grect_t rects[X_DAMAGE_MAX];} xdamage_t;
typedef struct {
    int front_index,ws_g_shm_id,ws_g2_shm_id;
    grect_t wsr,ws_damage;
    uint32_t ws_damage_valid;
} xinfo_t;
typedef struct {
    bool damage_staged,damage_full,direct_frame_valid;
    int damage_ws_g_id,ws_g_shm_id,ws_g2_shm_id;
    grect_t damage_rect;
    xinfo_t *xinfo;
    xdamage_t damage_list;
    uint32_t handoff_version;
} xwin_t;
#include "../src/damage_list.h"
enum { W=64,H=32 };
static unsigned work[H][W],front[H][W];
static uint32_t seed=17;
static unsigned sample(void){return seed=1664525u*seed+1013904223u;}
int main(void){
    xinfo_t info={.front_index=1,.ws_g_shm_id=2,.ws_g2_shm_id=3,.wsr={0,0,W,H}};
    xwin_t w={.xinfo=&info,.ws_g_shm_id=2,.ws_g2_shm_id=3};
    xdamage_t t={0};
    grect_t a={0,0,1,1},b={W-1,H-1,1,1};
    damage_add(&w,&a,W,H);
    assert(!damage_can_copy(&w,W,H));
    w.damage_full=true;
    damage_publish(&w,&t,true);
    damage_add(&w,&a,W,H);
    damage_add(&w,&b,W,H);
    assert(damage_can_copy(&w,W,H));
    damage_publish(&w,&t,true);
    assert(t.version==2 && t.count==2 && info.ws_damage_valid==X_DAMAGE_LIST);
    assert(info.ws_damage.w==W && info.ws_damage.h==H);
    damage_add(&w,&a,W,H);
    ++info.ws_g_shm_id;
    damage_add(&w,&b,W,H);
    assert(w.damage_full);
    damage_publish(&w,&t,false);
    assert(!info.ws_damage_valid);
    --info.ws_g_shm_id;
    damage_add(&w,&b,W,H);
    assert(!damage_can_copy(&w,W,H));
    damage_add(&w,&(grect_t){INT_MAX,INT_MAX,1,1},W,H);
    assert(w.damage_full);
    w.damage_list.version=UINT32_MAX;
    damage_publish(&w,&t,true);
    assert(t.version==1);
    for(int f=1;f<=5000;f++){
        xdamage_t old=t;
        int n=1+sample()%37;
        for(int i=0;i<n;i++){
            grect_t r={sample()%(W-6),sample()%(H-6),1+sample()%6,1+sample()%6};
            for(int y=r.y;y<r.y+r.h;y++)
                for(int x=r.x;x<r.x+r.w;x++)work[y][x]=f;
            damage_add(&w,&r,W,H);
            assert(!memcmp(&old,&t,sizeof(t)));
        }
        assert(damage_can_copy(&w,W,H));
        damage_publish(&w,&t,true);
        assert(t.count>0 && t.count<=X_DAMAGE_MAX);
        for(unsigned i=0;i<t.count;i++){
            grect_t r=t.rects[i];
            assert(flip_damage_valid(&r,W,H));
            for(unsigned j=0;j<i;j++){
                grect_t p=t.rects[j];
                assert(p.x>=r.x+r.w || r.x>=p.x+p.w || p.y>=r.y+r.h || r.y>=p.y+p.h);
            }
            for(int y=r.y;y<r.y+r.h;y++)
                memcpy(&front[y][r.x],&work[y][r.x],r.w*sizeof(unsigned));
        }
        assert(!memcmp(front,work,sizeof(front)));
    }
}
