#include "online.h"
#include <ewoksys/vdevice.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <strings.h>
#ifdef ONLINE_VIDEO
#include "../nsh/nsh.h"
static int dimensions[2];
static uint64_t origin;
int nsh_gallery_test(void) { return 0; }
void nsh_video_blit(graph_t *src,int x,int y,int w,int h) {
    graph_blt_fit_cpu(src,0,0,src->w,src->h,canvas,x,y,w,h);
}
#endif
static int movie,running;


/* PCM data is never handed to a shell. Play one 48 kHz stereo period
 * per pump and preserve the source cursor when pausing or seeking. */
static int fd=-1;
static uint8_t *data;
static unsigned rate,channels,frames;
static uint64_t played,due,last_draw;
static char title[96];
static unsigned u16(const uint8_t *p) { return p[0]|p[1]<<8; }
static unsigned u32(const uint8_t *p) { return u16(p)|(u16(p+2)<<16); }

static int control(int op,const void *bytes,int size) {
    proto_t in,out;
    PF->init(&in);
    PF->init(&out);
    if(size) PF->add(&in,bytes,size);
    int rc=dev_cntl("/dev/sound0",op,&in,&out);
    if(!rc) rc=proto_read_int(&out);
    PF->clear(&in);
    PF->clear(&out);
    return rc;
}
static void pause_audio(void) {
    if(fd>=0) {
        control(0xf1,NULL,0);
        close(fd);
        fd=-1;
    }
}
static int decode(FILE *f,unsigned size) {
    uint8_t header[16];
    if(fread(header,1,12,f)!=12 || memcmp(header,"RIFF",4) || memcmp(header+8,"WAVE",4)) return 0;
    unsigned end=u32(header+4);
    if(end<4 || end>size-8) return 0;
    end+=8;
    unsigned offset=0,length=0;
    rate=channels=0;
    for(unsigned pos=12;pos+8<=end;) {
        if(fseek(f,pos,SEEK_SET) || fread(header,1,8,f)!=8) return 0;
        unsigned n=u32(header+4);
        pos+=8;
        if(n>end-pos) return 0;
        if(!memcmp(header,"fmt ",4)) {
            if(n<16 || fread(header,1,16,f)!=16 || u16(header)!=1 || u16(header+14)!=16) return 0;
            rate=u32(header+4);
            channels=u16(header+2);
        } else if(!memcmp(header,"data",4)) { offset=pos; length=n; }
        pos+=n+(n&1);
    }
    if(!length || rate<8000 || rate>192000 || !channels || channels>2 || length%(2*channels)) return 0;
    data=malloc(length);
    if(!data || fseek(f,offset,SEEK_SET) || fread(data,1,length,f)!=length) {
        free(data); data=NULL; return 0;
    }
    frames=length/(2*channels);
    return 1;
}
static void release(void) {
    pause_audio();
#ifdef ONLINE_VIDEO
    if(movie) nsh_video_close();
#endif
    movie=running=0;
    free(data);
    data=NULL;
}

static void load(void) {
    release();
    frames=played=0;
    edit(0);
    if(!*field) {
        /* A low-amplitude five-second scale, available on minimal images. */
        strcpy(title,"Sound check");
        rate=48000; channels=1; frames=5*rate;
        data=malloc(frames*2);
        if(data) for(unsigned i=0;i<frames;i++) {
            unsigned period=192-16*(i/rate);
            int v=abs((int)(i%period)-(int)period/2)-period/4;
            ((int16_t*)data)[i]=v*32;
        }
    } else {
        const char *name=strrchr(field,'/');
        snprintf(title,sizeof(title),"%.43s",name ? name+1:field);
        struct stat st;
        const char *ext=strrchr(field,'.');
        int regular=*field=='/' && !stat(field,&st) && S_ISREG(st.st_mode) && st.st_size>=44;
        if(regular && ext && !strcasecmp(ext,".mp4")) {
#ifdef ONLINE_VIDEO
            /* Do not dispatch arbitrary playlists or network protocols. */
            char header[12];
            FILE *f=fopen(field,"rb");
            int ok=f && fread(header,1,sizeof(header),f)==sizeof(header) && !memcmp(header+4,"ftyp",4);
            if(f) fclose(f);
            int duration=ok ? nsh_video_info(field,dimensions):0;
            if(duration>0 && dimensions[0]>0 && dimensions[1]>0) {
                movie=1;
                frames=duration;
                rate=1000;
                snprintf(status,sizeof(status),"MP4   /   %d x %d   /   Muted preview",dimensions[0],dimensions[1]);
                klog("ONLINE_VIDEO_READY %d %d %d\n",dimensions[0],dimensions[1],duration);
            } else {
                nsh_video_close();
                strcpy(status,"Unable to decode local MP4 video");
            }
#else
            strcpy(status,"MP4 unavailable in this build. Open a 16-bit PCM WAV file.");
#endif
            return;
        }
        if(regular &&
           st.st_size<=32*1024*1024) {
            FILE *f=fopen(field,"rb");
            if(f) { decode(f,st.st_size); fclose(f); }
        }
    }
    if(!data) { frames=0; strcpy(status,"Open a 16-bit PCM WAV file up to 32 MiB."); }
    else {
        snprintf(status,sizeof(status),"PCM 16-bit   /   %u Hz   /   %s",rate,channels==1 ? "Mono":"Stereo");
        klog("ONLINE_AUDIO_READY %u %u\n",frames,rate);
    }
}
static void start(const char *path) {
    if(path) snprintf(field,sizeof(field),"%s",path);
    load();
}
static void submit(void) {
    if(editing) { load(); return; }
#ifdef ONLINE_VIDEO
    if(movie) {
        running=!running;
        if(played/48>=frames) played=0;
        origin=kernel_tic_ms(0)-played/48;
        due=0;
        klog("ONLINE_VIDEO_%s\n",running ? "PLAY":"PAUSE");
        return;
    }
#endif
    if(fd>=0) {
        pause_audio();
        strcpy(status,"Paused");
        klog("ONLINE_PAUSED\n");
        return;
    }
    if(!frames) return;
    int config[]={16,48000,2,1024,3,1024,0};
    fd=open("/dev/sound0",O_RDWR);
    if(fd<0 || control(0xf0,config,sizeof(config)) || control(0xf2,NULL,0)) {
        pause_audio();
        strcpy(status,"Audio output unavailable");
        klog("ONLINE_AUDIO_UNAVAILABLE\n");
        return;
    }
    if(played*rate/48000>=frames) played=0;
    due=last_draw=0;
    strcpy(status,"Playing");
}
static void sync_seek(void) {
#ifdef ONLINE_VIDEO
    if(movie && running) origin=kernel_tic_ms(0)-played/48;
#endif
}
static void scroll(int by) {
    if(!frames) return;
    int64_t next=(int64_t)played+by*48000;
    uint64_t end=(uint64_t)frames*48000/rate;
    played=next<0 ? 0:(uint64_t)next>end ? end:(uint64_t)next;
    sync_seek();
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
static int tick(uint64_t now) {
#ifdef ONLINE_VIDEO
    if(movie && running) {
        if(now<due) return due-now;
        uint64_t ms=now-origin;
        if(ms>=frames) {
            ms=frames;
            running=0;
            klog("ONLINE_VIDEO_END\n");
        }
        played=ms*48;
        due=now+66;
        dirty=1;
        return 66;
    }
#endif
    if(fd<0) return 250;
    if(now<due) return due-now;
    int16_t samples[2048];
    unsigned n=0;
    while(n<1024) {
        unsigned i=(played+n)*rate/48000;
        if(i>=frames) break;
        const uint8_t *p=data+i*channels*2;
        samples[n*2]=u16(p);
        samples[n*2+1]=u16(p+(channels-1)*2);
        n++;
    }
    if(!n) {
        pause_audio();
        strcpy(status,"Finished");
        klog("ONLINE_FINISHED\n");
        dirty=1;
        return 250;
    }
    int written=write(fd,samples,n*4);
    if(written<=0 || written%4 || (unsigned)written>n*4) {
        pause_audio();
        strcpy(status,"Audio write failed");
        dirty=1;
        return 250;
    }
    if(!due) klog("ONLINE_PLAYING\n");
    played+=written/4;
    due=now+written/192;
    if(now-last_draw>=100) { dirty=1; last_draw=now; }
    return 1;
}
static void finish(void) { release(); }
const page_t media={"media","Media",start,paint,tap,submit,scroll,tick,finish};
