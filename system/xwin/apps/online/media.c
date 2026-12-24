#include "online.h"
#include "media.inc"

static void start(const char *path) {
    if(path) snprintf(field,sizeof(field),"%s",path);
    load();
}
static void tap(int x,int y) {
    if(y<60 && x>=width-130) { *field=0; load(); }
    else if(y>=76 && y<120) {
        if(x>=width-112) load(); else edit(1);
    } else if(y>=height-214 && y<height-163 && width>96 && frames) {
        int u=x<48 ? 0:x>width-48 ? width-96:x-48;
        played=(uint64_t)frames*48000/rate*u/(width-96);
        sync_seek();
        klog("ONLINE_SEEK\n");
    } else if(y>=height-118 && y<height-76) {
        edit(0);
        if(x<width/2-66) scroll(-5);
        else if(x>width/2+66) scroll(5);
        else submit();
    }
}
static void paint(void) {
    button(width-130,9,110,"Example",BLUE);
#ifdef ONLINE_VIDEO
    entry(20,76,width-144,"Local WAV or MP4 path",0);
#else
    entry(20,76,width-144,"Absolute WAV path",0);
#endif
    button(width-112,76,92,"Open",TEAL);
    graph_fill_round(canvas,20,140,width-40,height-190,18,WHITE);
    if(!movie && height>=440) label(46,166,title,20,INK);
    if(width<=96 || !frames) return;
    int mid=(height+4)/2;
#ifdef ONLINE_VIDEO
    if(movie && height>362) {
        int w=width-96,h=height-350;
        if((int64_t)w*dimensions[1]>(int64_t)h*dimensions[0]) w=h*dimensions[0]/dimensions[1];
        else h=w*dimensions[1]/dimensions[0];
        int ms=played/48>=frames ? frames-1:played/48;
        if(!w || !h || !nsh_video_frame(ms,(width-w)/2,148,w,h,0)) {
            running=0;
            strcpy(status,"Unable to decode preview frame");
        }
    }
#endif
    if(!movie && height>=448) for(int x=48;x<width-48;x+=5) {
        unsigned i=(uint64_t)(x-48)*frames/(width-96);
        int a=abs((int16_t)u16(data+i*2*channels));
        int v=2+(a>4096 ? 35:a*35/4096);
        graph_fill_rect(canvas,x,mid-v,3,2*v,(uint64_t)i*48000<=played*rate ? TEAL:PLATE);
    }
    int w=(uint64_t)(width-96)*played*rate/48000/frames;
    graph_fill_rect(canvas,48,height-192,width-96,7,PLATE);
    graph_fill_rect(canvas,48,height-192,w,7,TEAL);
    char buf[48];
    unsigned cur=played/48000,end=frames/rate;
    snprintf(buf,sizeof(buf),"%u:%02u  /  %u:%02u",cur/60,cur%60,end/60,end%60);
    label(48,height-168,buf,15,MUTED);
    button(width/2-170,height-118,90,"-5 sec",PLATE);
    button(width/2-60,height-118,120,(running || fd>=0) ? "  Pause":"  Play",BLUE);
    button(width/2+80,height-118,90,"+5 sec",PLATE);
}
static void finish(void) { release(); }
const page_t media={"media","Media",start,paint,tap,submit,scroll,tick,finish};
