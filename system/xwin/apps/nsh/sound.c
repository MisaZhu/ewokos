/* Short PCM cues. Decode once, then mix overlapping voices a period at a
 * time on the single libx event loop. No JS references survive a call. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <quickjs.h>
#include <ewoksys/vfs.h>
#include "nsh.h"

#define MAX_CLIPS 64
#define MAX_VOICES 16
#define MAX_BYTES (8*1024*1024)
typedef struct {
    int16_t *data;
    unsigned rate, channels, frames;
    char name[96];
} clip_t;
typedef struct {
    clip_t *clip;
    double position, step, volume;
    int frames, written, peak;
} voice_t;
static clip_t clips[MAX_CLIPS];
static voice_t voices[MAX_VOICES];
static unsigned decoded;

static unsigned le16(const uint8_t *p) { return p[0] | (p[1]<<8); }
static unsigned le32(const uint8_t *p) { return le16(p) | (le16(p+2)<<16); }

static int decode(clip_t *clip,const uint8_t *p,size_t len,const char *name) {
    if(len<12 || len>MAX_BYTES || memcmp(p,"RIFF",4) || memcmp(p+8,"WAVE",4))return 0;
    size_t end=(size_t)le32(p+4)+8;
    if(end>len)return 0;
    unsigned channels=0,rate=0,bytes=0;
    const uint8_t *samples=NULL;
    for(size_t pos=12;pos+8<=end;){
        const uint8_t *tag=p+pos;
        unsigned n=le32(tag+4);
        pos+=8;
        if(n>end-pos)return 0;
        if(!memcmp(tag,"fmt ",4)) {
            if(n<16 || le16(p+pos)!=1 || le16(p+pos+14)!=16)return 0;
            channels=le16(p+pos+2);
            rate=le32(p+pos+4);
        } else if(!memcmp(tag,"data",4)){
            samples=p+pos;
            bytes=n;
        }
        pos+=n+(n&1);
    }
    if((channels!=1 && channels!=2) || rate<8000 || rate>192000 ||
       !bytes || bytes%(channels*2) || bytes>rate*channels*10 ||
       decoded+bytes>16*1024*1024)return 0;
    int16_t *data=malloc(bytes);
    if(!data)return 0;
    for(unsigned i=0;i<bytes/2;i++)data[i]=(int16_t)le16(samples+i*2);
    *clip=(clip_t){data,rate,channels,bytes/(channels*2),{0}};
    snprintf(clip->name,sizeof(clip->name),"%s",name);
    decoded+=bytes;
    return 1;
}

static int load_asset(clip_t *clip,const char *path) {
    if(!strncmp(path,"file://",7))path+=7;
    if(strncmp(path,"/apps/nsh/res/",14) || strstr(path,".."))return 0;
    FILE *f=fopen(path,"rb");
    if(!f)return 0;
    fseek(f,0,SEEK_END);
    long n=ftell(f);
    fseek(f,0,SEEK_SET);
    uint8_t *p=n>0 && n<=MAX_BYTES?malloc(n):NULL;
    int ok=p && fread(p,1,n,f)==(size_t)n && decode(clip,p,n,strrchr(path,'/')+1);
    free(p);
    fclose(f);
    return ok;
}

static void stop(clip_t *clip,int dispose){
    for(int i=0;i<MAX_VOICES;i++)
        if(voices[i].clip==clip)voices[i].clip=NULL;
    if(dispose && clip->data){
        decoded-=clip->frames*clip->channels*2;
        free(clip->data);
        clip->data=NULL;
    }
}

void nsh_sound_close(void){
    for(int i=0;i<MAX_CLIPS;i++)stop(&clips[i],1);
}

void nsh_sound_pump(void){
    int mix[2048]={0};
    int frames=0,counts[MAX_VOICES]={0};
    for(int i=0;i<MAX_VOICES;i++){
        voice_t *v=&voices[i];
        clip_t *c=v->clip;
        if(!c)continue;
        int n=0;
        for(;n<1024 && v->position<c->frames;n++,v->position+=v->step){
            unsigned a=(unsigned)v->position,b=a+1<c->frames?a+1:a;
            for(int k=0;k<2;k++){
                unsigned ch=c->channels==2?k:0;
                int x=c->data[a*c->channels+ch],y=c->data[b*c->channels+ch];
                int z=(x+(y-x)*(v->position-a))*v->volume;
                mix[n*2+k]+=z;
                if(abs(z)>v->peak)v->peak=abs(z);
            }
        }
        counts[i]=n;
        if(n>frames)frames=n;
    }
    if(!frames)return;
    int16_t pcm[2048];
    for(int i=0;i<frames*2;i++)
        pcm[i]=mix[i]>32767?32767:mix[i]<-32768?-32768:mix[i];
    int written=nsh_pcm_send((const uint8_t *)pcm,frames*4);
    for(int i=0;i<MAX_VOICES;i++){
        voice_t *v=&voices[i];
        if(!v->clip)continue;
        v->frames+=counts[i];
        v->written+=written<counts[i]*4?written:counts[i]*4;
        if(v->position>=v->clip->frames || written<frames*4){
            if(nsh_gallery_test())printf("NSH_SOUND name=%s frames=%d written=%d peak=%d\n",
                v->clip->name,v->frames,v->written,v->peak);
            v->clip=NULL;
        }
    }
}

static JSValue sound(JSContext *ctx,JSValueConst self,int argc,JSValueConst *argv){
    if(!argc){
        fsinfo_t info;
        return JS_NewBool(ctx,vfs_get_by_name("/dev/sound0",&info)==0);
    }
    if(argc==1){
        int id=0;
        while(id<MAX_CLIPS && clips[id].data)id++;
        if(id==MAX_CLIPS)return JS_ThrowRangeError(ctx,"Sound quota exceeded");
        clip_t *c=&clips[id];
        int ok;
        if(JS_IsString(argv[0])){
            const char *path=JS_ToCString(ctx,argv[0]);
            if(!path)return JS_EXCEPTION;
            ok=load_asset(c,path);
            JS_FreeCString(ctx,path);
        }else{
            size_t size;
            uint8_t *p=JS_GetArrayBuffer(ctx,&size,argv[0]);
            if(!p)return JS_EXCEPTION;
            ok=decode(c,p,size,"memory");
        }
        if(!ok)return JS_ThrowTypeError(ctx,"Invalid or unsupported PCM WAV");
        JSValue result=JS_NewArray(ctx);
        JS_SetPropertyUint32(ctx,result,0,JS_NewInt32(ctx,id));
        JS_SetPropertyUint32(ctx,result,1,JS_NewFloat64(ctx,(double)c->frames/c->rate));
        return result;
    }
    int id;
    if(JS_ToInt32(ctx,&id,argv[0]))return JS_EXCEPTION;
    if(id<0 || id>=MAX_CLIPS || !clips[id].data)return JS_UNDEFINED;
    if(argc==2)stop(&clips[id],JS_ToBool(ctx,argv[1]));
    else {
        double volume,rate;
        if(JS_ToFloat64(ctx,&volume,argv[1])||JS_ToFloat64(ctx,&rate,argv[2]))return JS_EXCEPTION;
        if(!(volume>=0 && volume<=1 && rate>=0.5 && rate<=2))
            return JS_ThrowRangeError(ctx,"Invalid sound parameters");
        for(int i=0;i<MAX_VOICES;i++)if(!voices[i].clip){
            voices[i]=(voice_t){&clips[id],0,rate*clips[id].rate/48000.,volume,0,0,0};
            break;
        }
    }
    return JS_UNDEFINED;
}

void register_sound(JSContext *ctx,JSValueConst global){
    JS_SetPropertyStr(ctx,global,"nativeSound",JS_NewCFunction(ctx,sound,"nativeSound",0));
}
