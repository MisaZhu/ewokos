/* A tagged paste must never cross a focus change, even when both editor
 * generations share a socket write and the compositor replies to both. */
#include <ewwl.h>
#include <ewoksys/klog.h>
#include <stdlib.h>
#include <string.h>

static uint32_t pixels[540][480];
#define REQUIRE(x) do { if(!(x)) { klog("P7_INPUT_FAIL line=%d\n",__LINE__); return 1; } } while(0)

static int exercise(ewwl_t *w) {
    const char *sample="Aé中🙂";
    unsigned down=0,up=0,cancelled=0,hold=0,scroll=0,pinch=0;
    int submitted=0,requested=0,pasted=0;
    REQUIRE(w && !ewwl_enable_touch(w));
    for(;;) {
        ewwl_event_t e;
        int rc=ewwl_poll(w,&e);
        REQUIRE(rc>=0 && e.type!=EWWL_CLOSE);
        if(!submitted && ewwl_ready(w)) {
            REQUIRE(!ewwl_present(w,pixels[0]));
            submitted=1;
        }
        if(e.type==EWWL_FOCUS && e.focus && !requested) {
            REQUIRE(ewwl_set_input(w,1)==1);
            REQUIRE(!ewwl_copy(w,"old") && !ewwl_paste(w));
            REQUIRE(ewwl_set_input(w,2)==1);
            REQUIRE(!ewwl_copy(w,sample) && !ewwl_paste(w));
            requested=1;
        }
        if(e.type==EWWL_PASTE) {
            REQUIRE(e.token==2 && !pasted && !strcmp(e.text,sample));
            pasted=1;
            klog("P7_PASTE_OK\n");
        }
        if(e.type>=EWWL_TOUCH_DOWN && e.type<=EWWL_TOUCH_CANCEL)
            REQUIRE(e.touch_id>=0 && e.touch_id<10);
        switch(e.type) {
        case EWWL_BUTTON: case EWWL_AXIS: return 1;
        case EWWL_TOUCH_DOWN: down|=1u<<e.touch_id; break;
        case EWWL_TOUCH_UP: up|=1u<<e.touch_id; break;
        case EWWL_TOUCH_CANCEL: cancelled|=1u<<e.touch_id; break;
        case EWWL_LONG_PRESS: hold++; break;
        case EWWL_SCROLL: scroll+=e.dy_fixed<0; break;
        case EWWL_PINCH: pinch+=e.dx_fixed>256; break;
        case EWWL_KEY:
            if(e.code==1 && e.down) {
                REQUIRE(pasted);
                if(down) {
                    REQUIRE(up==((1u<<1)|(1u<<2)|(1u<<4)|(1u<<8)));
                    REQUIRE(cancelled==(1u<<6) && down==(up|cancelled));
                    REQUIRE(hold==1 && scroll && pinch);
                    klog("P7_CONTACTS_OK\n");
                }
                klog("P7_INPUT_OK\n");
                return 0;
            }
        }
        if(!rc) REQUIRE(ewwl_wait(&w,1,100)>=0);
    }
}

int main(void) {
    ewwl_t *w=ewwl_open_app("Palette",480,540,"org.ewokos.palette",getenv("EW_START_TOKEN"));
    int status=exercise(w);
    ewwl_close(w);
    return status;
}
