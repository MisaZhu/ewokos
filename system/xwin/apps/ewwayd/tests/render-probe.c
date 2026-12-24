/* Test-only launcher installed by test_render.py after wlsession drops uid. */
#include <ewwl.h>
#include <ewoksys/proc.h>
#include <ewoksys/klog.h>
#include <unistd.h>
#include <string.h>

enum { W=600,H=300 };
static uint32_t pixels[W*H];
static void draw(int phase) {
    uint32_t a=0xffef603a,b=0xff3075fa;
    for(int y=0;y<H;y++) for(int x=0;x<W;x++) {
        uint32_t color=0xff293041;
        if(y>=100 && y<150) {
            if(x>=10 && x<60) color=phase&1 ? b:a;
            if(x>=W-60 && x<W-10) color=phase&1 ? a:b;
            if(x>=W/2-20 && x<W/2+20) color=0xff39cb74;
        }
        pixels[y*W+x]=color;
    }
}

int main(void) {
    if(getuid()<=1) return 1;
    int child=fork();
    if(child<0) return 1;
    if(child) return proc_exec("/apps/ewwayd/ewwayd-real native");
    proc_detach();
    sleep(3);
    ewwl_t *c=ewwl_open("Damage",W,H);
    const ewwl_rect_t rects[]={{10,100,50,50},{W-60,100,50,50}};
    int phase=0;
    while(c) {
        ewwl_event_t e;
        int n=ewwl_poll(c,&e);
        if(n<0 || (n && e.type==EWWL_CLOSE)) break;
        if(n && e.type==EWWL_FRAME) klog("P5_DRAWN step=%d\n",phase);
        if(n && (e.type==EWWL_RESIZE ||
                 (e.type==EWWL_KEY && e.down && e.code==30))) {
            if(e.w!=W || e.h!=H || !ewwl_ready(c)) break;
            draw(phase++);
            if(ewwl_present_damage(c,pixels,rects,2)) break;
        }
        if(!n) usleep(4000);
    }
    klog("P5_DRAW_FAIL\n");
    ewwl_close(c);
    return 1;
}
