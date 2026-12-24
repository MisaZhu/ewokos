/* QEMU probe invoked by test_wayland_runtime.py --windows. */
#include <ewwl.h>
#include <ewoksys/klog.h>
#include <stdlib.h>

enum { W=440,H=320 };
static ewwl_t *windows[2];
static int focus[2],dirty[2],frames[2],phase;
#define REQUIRE(test) do { if(!(test)) { klog("P6_WINDOWS_FAIL line=%d phase=%d\n",__LINE__,phase); return 1; } } while(0)

static int paint(int i) {
    ewwl_t *c=windows[i];
    int count=ewwl_width(c)*ewwl_height(c);
    uint32_t *b=malloc(count*4);
    if(!b) return -1;
    for(int k=0;k<count;k++) b[k]=i ? 0xff1a9256:0xff5655ac;
    int rc=ewwl_present(c,b);
    free(b);
    return rc;
}

static int run(void) {
    ewwl_t *root=windows[0]=ewwl_open_app("Palette",W,H,"org.ewokos.palette",getenv("EW_START_TOKEN"));
    REQUIRE(root);
    for(;;) {
        for(int i=0;i<2;i++) {
            ewwl_t *c=windows[i];
            if(!c) continue;
            ewwl_event_t e;
            int rc;
            while((rc=ewwl_poll(c,&e))>0) {
                REQUIRE(e.type!=EWWL_CLOSE);
                if(e.type==EWWL_FOCUS) focus[i]=e.focus;
                if(e.type==EWWL_RESIZE) dirty[i]=1;
                if(e.type==EWWL_FRAME) frames[i]++;
                if(e.type==EWWL_BUTTON && e.down) {
                    REQUIRE(i==1 && phase==2);
                    klog("P6_MODAL_CLICK\n");
                    phase++;
                }
                if(e.type==EWWL_KEY && e.down) {
                    REQUIRE(i==1 && phase==3 && e.code==30);
                    phase++;
                }
            }
            REQUIRE(rc==0);
            if(dirty[i] && ewwl_ready(c)) {
                REQUIRE(!paint(i));
                dirty[i]=0;
            }
        }
        int mode=ewwl_mode(root),w=ewwl_width(root),h=ewwl_height(root);
        if(!phase && frames[0] && focus[0]) {
            windows[1]=ewwl_open_child(root,"Modal",220,140,1);
            REQUIRE(windows[1]);
            phase++;
        } else if(phase==1 && focus[1] && !focus[0] && frames[1]) {
            REQUIRE(!ewwl_activate(root));
            klog("P6_MODAL_READY\n");
            phase++;
        } else if(phase==4) {
            REQUIRE(focus[1] && !focus[0]);
            ewwl_close(windows[1]);
            windows[1]=NULL;
            REQUIRE(!ewwl_activate(root));
            phase++;
        } else if(phase==5 && focus[0]) {
            REQUIRE(!ewwl_set_mode(root,EWWL_MAXIMIZED));
            phase++;
        } else if(phase==6 && mode==EWWL_MAXIMIZED && ewwl_ready(root)) {
            REQUIRE(w>2048 && h>H);
            REQUIRE(!ewwl_set_mode(root,EWWL_FULLSCREEN));
            phase++;
        } else if(phase==7 && mode==EWWL_FULLSCREEN && ewwl_ready(root)) {
            REQUIRE(w==2560 && h==1440);
            REQUIRE(!ewwl_set_mode(root,EWWL_NORMAL));
            phase++;
        } else if(phase==8 && mode==EWWL_NORMAL && ewwl_ready(root)) {
            REQUIRE(w==W && h==H);
            REQUIRE(!ewwl_set_mode(root,EWWL_MINIMIZED));
            phase++;
        } else if(phase==9 && mode==EWWL_MINIMIZED && !focus[0]) {
            REQUIRE(!ewwl_activate(root));
            phase++;
        } else if(phase==10 && mode==EWWL_NORMAL && focus[0]) {
            REQUIRE(w==W && h==H);
            klog("P6_WINDOWS_OK\n");
            return 0;
        }
        REQUIRE(ewwl_wait(windows,windows[1] ? 2:1,50)>=0);
    }
}

int main(void) {
    int rc=run();
    ewwl_close(windows[1]);
    ewwl_close(windows[0]);
    return rc;
}
