#!/bin/sh
# Extract the production accept, gate and opaque copy path into a pixel oracle.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
{
cat <<'C'
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define DISP_MAX 1
#define XWIN_TITLE_MAX 32
typedef struct {int x,y,w,h;} grect_t;
typedef struct {int w,h;unsigned pixels[120*120];} graph_t;
C
sed -n '/^#define X_DAMAGE_MAX/,/^} xdamage_t;/p' ../../libs/x/include/x/xcntl.h
cat <<'C'
typedef struct {
    unsigned update_requested,ws_damage_valid,alpha,display_index;
    char title[32];
    grect_t winr,wsr,ws_damage;
} xinfo_t;
#include "xdamage.h"
typedef struct {
    xinfo_t* xinfo;
    graph_t *frame_g,*ws;
    int accept_ms,frame_full,move_pending,shadow_valid,backdrop_drawn_generation,
        backdrop_generation,dirty,frame_dirty;
    char last_title[32];
    grect_t shadow_rect;
    xdamage_t damage;
    bool damage_used;
} xwin_t;
typedef struct {
    int display_num,xwm_retained_decorations;
    struct {struct {int round;} xwm_theme;} config;
    struct {int dirty;} displays[1];
} x_t;
#define frame_cuts_ws(x,w) true
#define win_bg_effect_active(x,w) false
#define win_comp_src(w) ((w)->ws)
#define X_COMPOSE 1
static int hits;
#define x_gpu_opaque_hit(w,h) (++hits)
static void x_blit(int op,graph_t *src,int x,int y,int w,int h,graph_t *dst,int dx,int dy,int dw,int dh) {
    assert(op==1 && w==dw && h==dh);
    for(int row=0; row<h; row++)
        memcpy(dst->pixels+(dy+row)*dst->w+dx,src->pixels+(y+row)*src->w+x,w*4);
}
C
sed -n '/^bool x_opaque_damage(/,/^}/p' xwin.c
echo 'static int draw(graph_t *disp_g,x_t *x,xwin_t *win,grect_t *out_dmg){'
sed -n '/^    grect_t part;$/,/^    }$/p' xrender.c
cat <<'C'
    return -1;
}
int main(void){
    struct {xinfo_t info; xdamage_t list;} shm={
        {.update_requested=1,.ws_damage_valid=X_DAMAGE_LIST,.winr={3,3,106,108},
         .wsr={5,8,100,100},.ws_damage={0,0,100,100}},
        {8,2,{{0,30,100,4},{40,0,5,100}}}};
    xdamage_t result;
#define CHECK(available,v) x_damage_read(&shm.info,&result,v,available)
    assert(!CHECK(sizeof(shm),7)); /* crossing bands */
    shm.list.rects[0]=(grect_t){0,30,4,70};
    shm.list.rects[1]=(grect_t){40,0,60,8};
    assert(!CHECK(sizeof(shm)-1,7));
    assert(!CHECK(sizeof(shm),8));
    assert(!CHECK(sizeof(shm),6));
#define BAD(field,value) do{int old=field;field=value;assert(!CHECK(sizeof(shm),7));field=old;}while(0)
    BAD(shm.list.count,17); BAD(shm.list.count,1); BAD(shm.list.version,0);
    BAD(shm.list.rects[1].x,-1); BAD(shm.list.rects[1].w,INT32_MAX);
    BAD(shm.list.rects[1].h,0); BAD(shm.info.ws_damage.w,99);
    assert(CHECK(sizeof(shm),7));
    static graph_t ws={.w=100,.h=100}, frame={.w=106,.h=108}, screen={.w=120,.h=120};
    xwin_t w={.xinfo=&shm.info,.frame_g=&frame,.ws=&ws,.shadow_valid=1,
        .accept_ms=1,.shadow_rect=shm.info.winr,.damage=result};
    x_t x={.display_num=1,.xwm_retained_decorations=1};
    x.config.xwm_theme.round=10;
    grect_t r;
    assert(draw(&screen,&x,&w,&r)<0); /* real corner touched */
    shm.list.rects[0]=(grect_t){0,30,4,60};
    shm.list.rects[1]=(grect_t){40,0,40,8};
    shm.info.ws_damage=(grect_t){0,0,80,90};
    assert(CHECK(sizeof(shm),7)); w.damage=result;
    for(int i=0;i<10000;i++)ws.pixels[i]=i+1;
    assert(!draw(&screen,&x,&w,&r) && hits==2);
    for(int y=0;y<100;y++)for(int col=0;col<100;col++){
        bool changed=(col<4 && y>=30 && y<90) || (col>=40 && col<80 && y<8);
        unsigned pixel=changed?ws.pixels[y*100+col]:0;
        assert(screen.pixels[(8+y)*120+5+col]==pixel);
        assert(frame.pixels[(5+y)*106+2+col]==pixel);
    }
}
C
} > "$tmp/test.c"
cc -std=c99 -Wall -Werror -I. "$tmp/test.c" -o "$tmp/test"
"$tmp/test"
echo SERVER_DAMAGE_OK
