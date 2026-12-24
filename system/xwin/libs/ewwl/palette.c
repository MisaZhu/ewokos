/* A tiny colour swatch picker. Click a tile to copy its #RRGGBB value.
 * No X server, font daemon or graphics toolkit is required. */
#include "ewwl.h"
#include "../../apps/ewwayd/theme.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ewoksys/klog.h>

static const uint32_t tiles[]={
    0xffe24555,0xffed8538,0xfff8c44f,0xff62b176,0xff428ded,0xff9362db,
    0xffc32042,0xffd75a17,0xffe89e27,0xff229761,0xff275bd4,0xff6b44cc,
    0xff8c1648,0xffaa3406,0xffbe6815,0xff08674b,0xff173c96,0xff462b85,
    0xff131923,0xff324158,0xff727e91,0xffabb5c4,0xffd4dae2,0xfff8fafc
};
static const uint16_t digits[]={
    075557,026227,071747,071717,055711,074717,074757,071111,
    075757,075717,025755,065656,074447,065556,074647,074644
};
static int tile(int x,int y,int w,int h) {
    int top=h>44 ? h-44:h;
    return x<0 || y<0 || x>=w || y>=top ? -1:(y*4/top)*6+x*6/w;
}
static ew_theme_t palette;
static void paint(uint32_t *pixels,int w,int h,uint32_t color) {
    for(int y=0;y<h;y++) for(int x=0;x<w;x++) {
        int i=tile(x,y,w,h);
        pixels[y*w+x]=i<0 ? color:tiles[i];
        // Theme the selection ring, never the sampled swatch.
        if(i>=0 && palette.focus && tiles[i]==color &&
           (tile(x-2,y,w,h)!=i || tile(x+2,y,w,h)!=i ||
            tile(x,y-2,w,h)!=i || tile(x,y+2,w,h)!=i))
            pixels[y*w+x]=palette.focus;
    }
    if(w<86 || h<=44) return;
    uint32_t ink=((color>>8)&255)>150 ? 0xff101827:0xffffffff;
    for(int i=0;i<6;i++) {
        uint16_t bits=digits[(color>>(4*(5-i)))&15];
        for(int y=0;y<15;y++) for(int x=0;x<9;x++)
            if(bits&(1u<<(14-3*(y/3)-x/3)))
                pixels[(h-30+y)*w+w-82+i*12+x]=ink;
    }
}
static uint32_t color;
static int mapped;

static int run(ewwl_t *c,int test) {
    int redraw=1,frames=0,sent=0;

    for(unsigned tick=0;!test || tick<5000;tick++) {
        ewwl_event_t e;
        int n=ewwl_poll(c,&e);
        if(n<0) return 1;
        if(n) {
            if(e.type==EWWL_CLOSE || (e.type==EWWL_KEY && e.code==1 && e.down)) return test;
            if(e.type==EWWL_RESIZE) redraw=1;
            if(e.type==EWWL_THEME) {
                memcpy(&palette,e.text,sizeof(palette));
                redraw=1;
            }
            int i=-1;
            if(e.type==EWWL_BUTTON && e.code==272 && e.down)
                i=tile(e.x,e.y,e.w,e.h);
            if(e.type==EWWL_TEXT && !e.text[1] && e.text[0]>='1' && e.text[0]<='6')
                i=e.text[0]-'1';
            if(i>=0) {
                color=tiles[i];
                char text[8];
                snprintf(text,sizeof(text),"#%06X",(unsigned)(color&0xffffff));
                if(e.focus && ewwl_copy(c,text)) return 1;
                redraw=1;
            }
            if(e.type==EWWL_FRAME) {
                mapped=1;
                frames++;
                if(test && frames==1) { color=tiles[1]; redraw=1; }
            }
            if(test && frames>=2 && e.focus && !sent) {
                if(ewwl_copy(c,"#ED8538") || ewwl_paste(c)) return 1;
                sent=1;
            }
            if(test && sent && e.type==EWWL_PASTE && !strcmp(e.text,"#ED8538")) return 0;
        }
        if(redraw && ewwl_ready(c)) {
            int w=ewwl_width(c),h=ewwl_height(c);
            uint32_t *pixels=malloc(w*h*4);
            if(!pixels) return 1;
            paint(pixels,w,h,color);
            int rc=ewwl_present(c,pixels);
            free(pixels);
            if(rc<0) return 1;
            redraw=rc;
        }
        if(!n && ewwl_wait(&c,1,test ? 4:50)<0) usleep(4000);
    }
    return 1;
}
int main(int argc,char **argv) {
    int reopen=argc==2 && !strcmp(argv[1],"--test-reopen");
    int test=reopen || (argc==2 && !strcmp(argv[1],"--test"));
    /* Probes run outside the managed launcher and must not claim its id. */
    if(test) {
        unsetenv("EW_APP_ID");
        unsetenv("EW_START_TOKEN");
    }
    color=tiles[0];
    int rc=1;
    ewwl_t *c;
    unsigned attempts=0;
    for(;;) {
        c=test ? ewwl_open("Palette",360,260) :
            ewwl_open_app("Palette",360,260,"org.ewokos.palette",
                          attempts ? NULL:getenv("EW_START_TOKEN"));
        if(c && !test) ewwl_enable_theme(c);
        mapped=0;
        rc=c ? run(c,test):1;
        ewwl_close(c);
        if(!rc || test || (!mapped && !attempts)) break;
        if(mapped) attempts=0;
        if(attempts>=8) break;
        usleep(100000u<<(attempts<4 ? attempts:4));
        attempts++;
    }
    if(test || rc) {
        const char *result=rc ? "EWWL_PALETTE_FAIL":"EWWL_PALETTE_OK";
        klog("%s\n",result);
        if(reopen) {
            if(rc) return 1;
            sleep(1);
            color=tiles[0];
            c=ewwl_open("Palette",360,260);
            rc=c ? run(c,0):1;
            ewwl_close(c);
            klog("EWWL_REOPEN_EXIT %d\n",rc);
            return rc;
        }
        printf("%s\n",result);
        fflush(stdout);
    }
    return rc;
}
