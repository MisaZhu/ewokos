#include "online.h"
#include "browser.inc"

static void submit(void) { navigate(field,1); }
static void scroll(int by) {
    first+=by;
    int max=total-(height-184)/30;
    if(first>max) first=max;
    if(first<0) first=0;
}
static void start(const char *path) { navigate(path ? path:"about:home",0); }
static void tap(int x,int y) {
    if(loading) return;
    if(y<60) {
        if(x>=width-108) navigate("about:home",1);
        else if(x>=width-210 && depth) navigate(back[--depth],0);
    } else if(y<134) {
        if(x>=width-96) submit(); else edit(1);
    } else if(y>=150 && y<height-42) {
        int i=first+(y-150)/30;
        if(i<total && *lines[i].href) navigate(lines[i].href,1);
    }
}
static void paint(void) {
    button(width-210,9,90,"Back",depth ? BLUE:PLATE);
    button(width-108,9,88,"Home",BLUE);
    entry(20,76,width-128,"URL or local file",0);
    button(width-96,76,76,"Go",TEAL);
    graph_fill_round(canvas,20,134,width-40,height-175,14,WHITE);
    for(int i=first,y=150;i<total && y+27<height-42;i++,y+=30) {
        line_t *l=&lines[i];
        graph_set_clip(canvas,38,y,width-76,30);
        int advance=label(38,y,l->text,l->heading ? 21:15,*l->href ? BLUE:INK);
        if(*l->href) graph_fill_rect(canvas,38,y+(l->heading ? 26:20),advance,1,BLUE);
        graph_unset_clip(canvas);
    }
}
static void finish(void) { if(loading) pthread_detach(worker); }
const page_t browser={"browser","Browser",start,paint,tap,submit,scroll,tick,finish};
