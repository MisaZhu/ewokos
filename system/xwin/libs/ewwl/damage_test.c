/* First paint a stable marker, then alternate two distant 50x50 tiles.
 * Deliberately poison the private canvas outside the damage to detect
 * accidental whole-buffer copies on the second and third commits. */
#include <ewwl.h>
#include <ewoksys/klog.h>
#include <stdlib.h>
#include <stdint.h>

enum { W=360,H=260 };
static const ewwl_rect_t dirty[]={{10,10,50,50},{300,200,50,50}};
static uint32_t image[H][W];

static void paint(unsigned n) {
    for(unsigned y=0;y<H;y++) for(unsigned x=0;x<W;x++)
        image[y][x]=n ? 0xffff00ff:0xff154968;
    for(unsigned i=0;i<2;i++)
        for(int y=dirty[i].y;y<dirty[i].y+50;y++)
            for(int x=dirty[i].x;x<dirty[i].x+50;x++)
                image[y][x]=n==2 ? (i ? 0xff9966cc:0xff22aa55):((n+i)&1) ? 0xffff8822:0xff22ccbb;
}

int main(void) {
    ewwl_t *c=ewwl_open_app("Palette",W,H,"org.ewokos.palette",getenv("EW_START_TOKEN"));
    if(!c) return 1;
    unsigned n=0;
    for(;;) {
        ewwl_event_t e;
        int rc=ewwl_poll(c,&e);
        if(rc<0) break;
        if(e.type==EWWL_CLOSE) { ewwl_close(c); return n<3; }
        if(e.type==EWWL_FRAME) klog("EW_DAMAGE frame=%u\n",++n);
        if(n<3 && ewwl_ready(c)) {
            if(ewwl_width(c)!=W || ewwl_height(c)!=H) break;
            paint(n);
            if(ewwl_present_damage(c,image[0],dirty,2)) break;
        }
        if(!rc && ewwl_wait(&c,1,100)<0) break;
    }
    ewwl_close(c);
    return 1;
}
