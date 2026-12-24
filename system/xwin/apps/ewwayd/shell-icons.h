#pragma once
#include "app-registry.h"
#include "theme.h"

/* Closed app IDs only. Normalized 24-unit artwork, no font dependency, no
 * image resampling and no filesystem work during a resident frame. */
static inline void shell_glyph(graph_t *g,grect_t r,unsigned app) {
    const ew_theme_t *t=theme_current();
    int n=r.w<r.h?r.w:r.h;
    if(n<12 || app>EW_APP_COUNT) return;
    int x=r.x+(r.w-n)/2,y=r.y+(r.h-n)/2;
    word ink=t->icons ? t->on_accent:t->ink;
    word mark=t->icons ? ink:t->accent;
    word tile=t->icons ? t->accent:t->surface;
    if(!app) { mark=t->accent; ink=t->on_accent; tile=mark; }
    int radius=t->radius ? n/4:0;
    graph_fill_round(g,x,y,n,n,radius,tile);
    int stroke=(n+8)/16;
#define U(a) (((a)*n+12)/24)
#define LINE(a,b,c,d,col) do { \
    int steep=abs((d)-(b))>abs((c)-(a)); \
    for(int k=0;k<stroke;k++) { \
        int dx=steep?k-stroke/2:0,dy=steep?0:k-stroke/2; \
        graph_line(g,x+U(a)+dx,y+U(b)+dy,x+U(c)+dx,y+U(d)+dy,col); \
    } \
} while(0)
#define RING(a,b,rad,col) graph_circle(g,x+U(a),y+U(b),U(rad),stroke,col)
#define DOT(a,b,rad,col) graph_fill_circle(g,x+U(a),y+U(b),U(rad),col)
#define BOX(a,b,w,h,col) do { for(int k=0;k<stroke;k++) \
    graph_rect(g,x+U(a)+k,y+U(b)+k,U(w)-2*k,U(h)-2*k,col); } while(0)
    switch(app) {
    case EW_APP_NONE:
        LINE(6,6,6,18,ink); LINE(6,6,18,6,ink);
        LINE(6,12,15,12,ink); LINE(6,18,18,18,ink);
        break;
    case EW_APP_notes:
        BOX(5,4,14,16,ink); LINE(8,9,16,9,mark); LINE(8,13,14,13,mark);
        break;
    case EW_APP_calc:
        LINE(5,8,11,8,ink); LINE(8,5,8,11,ink); LINE(14,8,20,8,mark);
        LINE(6,14,10,18,ink); LINE(6,18,10,14,ink);
        LINE(14,15,20,15,mark); LINE(14,18,20,18,mark);
        break;
    case EW_APP_counter:
        LINE(4,12,12,12,mark); LINE(8,8,8,16,mark);
        LINE(14,9,18,6,ink); LINE(18,6,18,18,ink); LINE(15,18,20,18,ink);
        break;
    case EW_APP_palette:
        RING(12,12,8,ink); DOT(9,10,2,mark); DOT(15,10,2,ink); DOT(12,15,2,mark);
        break;
    case EW_APP_gallery:
        BOX(4,4,7,7,ink); BOX(13,4,7,7,ink); BOX(4,13,7,7,ink); BOX(13,13,7,7,mark);
        break;
    case EW_APP_gomoku:
        DOT(8,8,3,ink); RING(16,8,3,mark); RING(8,16,3,mark); DOT(16,16,3,ink);
        break;
    case EW_APP_activity:
        LINE(3,13,7,13,ink); LINE(7,13,10,5,mark); LINE(10,5,14,19,mark);
        LINE(14,19,17,13,mark); LINE(17,13,21,13,ink);
        break;
    case EW_APP_files:
        BOX(4,8,16,11,ink); LINE(5,8,5,5,mark); LINE(5,5,11,5,mark); LINE(11,5,14,8,mark);
        break;
    case EW_APP_terminal:
        LINE(5,6,11,12,mark); LINE(11,12,5,18,mark); LINE(12,18,19,18,ink);
        break;
    case EW_APP_settings:
        for(int i=0;i<3;i++) {
            LINE(5,6+6*i,19,6+6*i,ink);
            DOT(i==1?9:15,6+6*i,2,mark);
        }
        break;
    case EW_APP_images:
        BOX(4,5,16,14,ink); DOT(15,9,1,mark);
        LINE(5,16,10,11,mark); LINE(10,11,17,18,mark);
        break;
    case EW_APP_editor:
        LINE(4,19,8,19,ink); LINE(4,19,4,15,ink);
        LINE(4,15,15,4,mark); LINE(15,4,19,8,ink); LINE(19,8,8,19,mark);
        break;
    case EW_APP_calendar:
        BOX(4,6,16,14,ink); LINE(4,10,19,10,mark);
        LINE(8,4,8,7,ink); LINE(16,4,16,7,ink); DOT(9,15,1,mark);
        break;
    case EW_APP_network:
        LINE(12,7,6,16,mark); LINE(12,7,18,16,mark); LINE(6,16,18,16,mark);
        DOT(12,6,2,ink); DOT(6,17,2,ink); DOT(18,17,2,ink);
        break;
    case EW_APP_browser:
        RING(12,12,8,ink); LINE(5,12,19,12,mark); LINE(12,4,12,20,mark);
        break;
    case EW_APP_media:
        LINE(8,5,8,19,ink); LINE(8,5,19,12,mark); LINE(19,12,8,19,mark);
        break;
    case EW_APP_desktop:
        BOX(4,5,16,12,ink); LINE(12,17,12,20,mark); LINE(8,20,16,20,mark);
        break;
    }
#undef BOX
#undef DOT
#undef RING
#undef LINE
#undef U
}
