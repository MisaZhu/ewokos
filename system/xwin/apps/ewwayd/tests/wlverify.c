/* Read-only checks of XWin's composed backbuffer, not physical scanout.
 * Only count expected RGB markers. Never copy or export the image. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifndef WLVERIFY_TEST
#include <unistd.h>
#include <x/xwin.h>
#endif

enum { W=1280, H=800, BAR=0x152539, PAPER=0xf7f9fc };
enum { DESKTOP, MENU, NOTES, CALC, BOTH, DEMO, DEMO2, DEMO3 };
static const uint32_t quad[][4]={
    {0x18bad0,0xfd8050,0x6554ce,0xfad254},
    {0xe34289,0x49c66e,0x4d76fa,0xf29d38},
    {0x9942ee,0x11bb88,0xa07955,0x77aadd}
};
typedef struct {
    const volatile uint32_t *pixels;
    int width,height;
} view_t;
typedef struct {
    unsigned bar,dock,menu,notes,body,calc,keys,q[4];
} counts_t;

static uint32_t rgb(view_t v,int x,int y) {
    return v.pixels[(size_t)y*v.width+x]&0xffffff;
}

static unsigned count(view_t v,int x,int y,int w,int h,uint32_t color) {
    unsigned n=0;
    for(int j=y;j<y+h;j+=4)
        for(int i=x;i<x+w;i+=4)
            n+=rgb(v,i,j)==color;
    return n;
}

static int desktop(view_t v,int mode,counts_t *out) {
    /* Find the first row of the solid bar. Ignore text, icons and cursor. */
    for(int y=0;y<=v.height-H;y++)
        for(int x=0;x<=v.width-W;x++) {
            if(rgb(v,x,y+20)!=BAR || (x && rgb(v,x-1,y+20)==BAR) ||
               rgb(v,x+W-1,y+20)!=BAR || rgb(v,x+600,y)!=BAR ||
               (y && rgb(v,x+600,y-1)==BAR)) continue;
            counts_t c={0};
            c.bar=count(v,x,y,W,40,BAR);
            if(c.bar<2600) continue;
            c.dock=count(v,x+560,y+715,160,72,PAPER);
            c.menu=count(v,x+12,y+48,296,196,PAPER);
            for(int j=48;j<705;j+=4)
                for(int i=0;i<W;i+=4) {
                    switch(rgb(v,x+i,y+j)) {
                    case 0xfff1cb: c.notes++; break;
                    case 0xfffefa: c.body++; break;
                    case 0x182840: c.calc++; break;
                    case 0x2b405d: c.keys++; break;
                    }
                }
            *out=c;
            if(c.dock<230 || (mode==MENU && c.menu<2500)) continue;
            if((mode==NOTES || mode==BOTH) && (c.notes<550 || c.body<3200)) continue;
            if((mode==CALC || mode==BOTH) && (c.calc<500 || c.keys<600)) continue;
            return 1;
        }
    return 0;
}

static int demo(view_t v,int mode,counts_t *out) {
    const uint32_t *colors=quad[mode-DEMO];
    for(int y=0;y<=v.height-200;y+=8)
        for(int x=0;x<=v.width-320;x+=8) {
            /* Sample inside each quadrant to tolerate unaligned origins. */
            if(rgb(v,x+128,y+68)!=colors[0] || rgb(v,x+192,y+68)!=colors[1] ||
               rgb(v,x+128,y+132)!=colors[2] || rgb(v,x+192,y+132)!=colors[3]) continue;
            counts_t c={0};
            int pass=1;
            for(int i=0;i<4;i++) {
                c.q[i]=count(v,x+8+160*(i%2),y+8+100*(i/2),144,84,colors[i]);
                if(c.q[i]<650) pass=0;
            }
            *out=c;
            if(pass) return 1;
        }
    return 0;
}

#ifndef WLVERIFY_TEST
int main(int argc,char **argv) {
    static const char *names[]={"desktop","menu","notes","calc","both","demo","demo2","demo3"};
    int mode=DESKTOP;
    if(argc==2) while(mode<=DEMO3 && strcmp(argv[1],names[mode])) mode++;
    if(argc>2 || mode>DEMO3) {
        printf("usage: wlverify [desktop|menu|notes|calc|both|demo|demo2|demo3]\n");
        return 2;
    }
    graph_t g={0};
    if(x_fetch_screen_graph(0,&g) || !g.buffer || g.w<320 || g.h<200 ||
       g.w>16384 || g.h>16384) {
        printf("wlverify XWin buffer unavailable\n");
        return 2;
    }
    view_t v={g.buffer,g.w,g.h};
    counts_t c={0};
    int stable=0;
    for(int tries=0;tries<12;tries++) {
        memset(&c,0,sizeof(c));
        int pass=mode>=DEMO ? demo(v,mode,&c):desktop(v,mode,&c);
        stable=pass ? stable+1:0;
        if(stable==2) break;
        usleep(100000);
    }
    printf("wlverify %s %s bar=%u dock=%u menu=%u notes=%u body=%u calc=%u keys=%u quad=%u,%u,%u,%u\n",
           names[mode],stable==2 ? "PASS":"FAIL",c.bar,c.dock,c.menu,c.notes,c.body,
           c.calc,c.keys,c.q[0],c.q[1],c.q[2],c.q[3]);
    return stable==2 ? 0:1;
}
#endif
