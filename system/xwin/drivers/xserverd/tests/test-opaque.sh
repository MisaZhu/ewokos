#!/bin/sh
# Exercise the actual opaque-damage gate and both GPU copies with host surfaces.
set -eu
cd "$(dirname "$0")/.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
{
cat <<'C'
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define DISP_MAX 1
#define XWIN_TITLE_MAX 32
typedef struct {int x,y,w,h;} grect_t;
typedef struct {int w,h;} graph_t;
typedef struct {
    int update_requested,ws_damage_valid,alpha,display_index;
    char title[32];
    grect_t winr,wsr,ws_damage;
} xinfo_t;
typedef struct {
    xinfo_t* xinfo;
    graph_t *frame_g,*ws;
    int accept_ms,frame_full,move_pending,shadow_valid,backdrop_drawn_generation,
        backdrop_generation,dirty,frame_dirty;
    char last_title[32];
    grect_t shadow_rect;
    struct {uint32_t count; grect_t rects[16];} damage;
    bool damage_used;
} xwin_t;
typedef struct {
    int display_num,xwm_retained_decorations, bg, rounded;
    struct {struct {int round;} xwm_theme;} config;
    struct {int dirty;} displays[1];
} x_t;
#define frame_cuts_ws(x,w) ((x)->rounded)
#define win_bg_effect_active(x,w) ((x)->bg)
#define win_comp_src(w) ((w)->ws)
#define X_COMPOSE 1
static int copies,hits,expected_y=698,ring=1;
static void x_gpu_opaque_hit(int w,int h) {assert(w*h==848*120); hits++;}
static graph_t front={1080,850}, frame={1094,884}, display={2560,1600};
static void x_blit(int op,graph_t *src,int x,int y,int w,int h,graph_t *dst,int dx,int dy,int dw,int dh) {
    assert(op==1 && src==&front && x==232 && y==expected_y && w==848 && h==120);
    assert(w==dw && h==dh);
    if(!copies++ && ring)assert(dst==&frame && dx==233 && dy==expected_y+21);
    else assert(dst==&display && dx==972 && dy==expected_y+457);
}
C
sed -n '/^bool x_opaque_damage(/,/^}/p' xwin.c
echo 'static int draw(graph_t *disp_g,x_t *x,xwin_t *win,grect_t *out_dmg){'
sed -n '/^    grect_t part;$/,/^    }$/p' xrender.c
cat <<'C'
    return -1;
}
int main(void){
    xinfo_t i={.update_requested=1,.ws_damage_valid=1,.winr={739,436,1094,884},
        .wsr={740,457,1080,850},.ws_damage={232,698,848,120}};
    xwin_t w={.xinfo=&i,.frame_g=&frame,.ws=&front,.accept_ms=1,
        .shadow_valid=1,.shadow_rect=i.winr,.dirty=1,.frame_dirty=1};
    x_t x={.display_num=1,.xwm_retained_decorations=1,.rounded=1};
    x.config.xwm_theme.round=18;
    grect_t r;
#define REJECT(field,val) do { int old=field; field=val; assert(draw(&display,&x,&w,&r)==-1 && !copies); field=old; } while(0)
    REJECT(i.display_index,1); REJECT(x.display_num,0); REJECT(i.wsr.x,0); REJECT(i.wsr.y,999);
    REJECT(w.frame_full,1); REJECT(x.bg,1); REJECT(i.alpha,1);
    REJECT(w.accept_ms,0); REJECT(x.displays[0].dirty,1); REJECT(w.shadow_valid,0);
    REJECT(w.backdrop_generation,1); REJECT(w.move_pending,1); REJECT(w.shadow_rect.y,1);
    REJECT(i.title[0],'A'); REJECT(i.ws_damage.y,730); REJECT(i.ws_damage.w,INT32_MAX);
    REJECT(i.ws_damage.x,-1); REJECT(i.ws_damage.w,0); REJECT(front.w,1);
    assert(draw(&display,&x,&w,&r)==0 && copies==2);
    assert(r.x==972 && r.y==1155 && r.w==848 && r.h==120);
    assert(!i.ws_damage_valid && !w.dirty && !w.frame_dirty);
    assert(i.update_requested && w.accept_ms && hits==1);
    expected_y=i.ws_damage.y=0;
    i.ws_damage_valid=1;
    copies=0;
    REJECT(x.config.xwm_theme.round,24);
    assert(draw(&display,&x,&w,&r)==0 && copies==2 && hits==2);
    expected_y=i.ws_damage.y=730;
    i.ws_damage_valid=1;
    copies=x.rounded=ring=0;
    assert(draw(&display,&x,&w,&r)==0 && copies==1 && hits==3);
    assert(r.y==1187 && !i.ws_damage_valid);
}
C
} > "$d/check.c"
cc -std=c99 -Wall -Werror "$d/check.c" -o "$d/check"
"$d/check"
echo OPAQUE_DAMAGE_OK
