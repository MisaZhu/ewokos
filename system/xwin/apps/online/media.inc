/* Shared by the native and NSH frontends. */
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
