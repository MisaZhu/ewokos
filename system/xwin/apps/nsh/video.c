/* One local FFmpeg player per window. Media timestamps drive decode rather
 * than treating an input stream as a fixed-rate array of frame numbers. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <ewoksys/devcmd.h>
#include <ewoksys/proto.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include "nsh.h"

static AVFormatContext *file;
static AVCodecContext *video, *audio;
static AVPacket *packet;
static AVFrame *frame;
static struct SwsContext *scale;
static SwrContext *resample;
static int vi, ai, pts, last_request, duration, pcm=-1;
static int eof;
static graph_t *image;
static char source[256];

static int control(int op, const void *data, int length) {
    proto_t in,out;
    PF->init(&in);
    PF->init(&out);
    if(length) PF->add(&in,data,length);
    int result=dev_cntl("/dev/sound0",op,&in,&out);
    if(!result) result=proto_read_int(&out);
    PF->clear(&in);
    PF->clear(&out);
    return result;
}

static void silence(void) {
    if(pcm>=0) {
        control(0xf1,NULL,0);
        close(pcm);
    }
    pcm=-1;
}

void nsh_video_close(void) {
    silence();
    if(image) graph_free(image);
    image=NULL;
    sws_freeContext(scale);
    scale=NULL;
    swr_free(&resample);
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&audio);
    avcodec_free_context(&video);
    avformat_close_input(&file);
    source[0]=0;
}

static AVCodecContext *decoder(int stream) {
    if(stream<0) return NULL;
    AVCodecParameters *params=file->streams[stream]->codecpar;
    const AVCodec *codec=avcodec_find_decoder(params->codec_id);
    if(!codec) return NULL;
    AVCodecContext *ctx=avcodec_alloc_context3(codec);
    if(!ctx) return NULL;
    ctx->max_pixels=4096*2160;
    ctx->thread_count=1;
    if(avcodec_parameters_to_context(ctx,params)<0 || avcodec_open2(ctx,codec,NULL)<0)
        avcodec_free_context(&ctx);
    return ctx;
}

int nsh_video_info(const char *path, int *dimensions) {
    if(path[0]!='/' || strlen(path)>=sizeof(source)) return 0;
    if(strcmp(path,source)) {
        nsh_video_close();
        av_log_set_level(AV_LOG_ERROR);
        if(avformat_open_input(&file,path,NULL,NULL)<0 || avformat_find_stream_info(file,NULL)<0)
            goto fail;
        vi=av_find_best_stream(file,AVMEDIA_TYPE_VIDEO,-1,-1,NULL,0);
        ai=av_find_best_stream(file,AVMEDIA_TYPE_AUDIO,-1,-1,NULL,0);
        video=decoder(vi);
        audio=decoder(ai);
        frame=av_frame_alloc();
        packet=av_packet_alloc();
        if(!video || !frame || !packet || file->duration<=0 || file->duration/1000>INT32_MAX)
            goto fail;
        duration=(int)(file->duration/1000);
        if(audio) {
            AVChannelLayout stereo=AV_CHANNEL_LAYOUT_STEREO;
            if(swr_alloc_set_opts2(&resample,&stereo,AV_SAMPLE_FMT_S16,48000,
                    &audio->ch_layout,audio->sample_fmt,audio->sample_rate,0,NULL)<0 ||
               swr_init(resample)<0) goto fail;
        }
        pts=last_request=-1;
        eof=0;
        strcpy(source,path);
        if(nsh_gallery_test()) printf("NSH_MEDIA video=%s size=%dx%d audio=%s duration=%d\n",
            video->codec->name, video->width, video->height, audio?audio->codec->name:"none", duration);
    }
    dimensions[0]=video->width;
    dimensions[1]=video->height;
    return duration;
fail:
    nsh_video_close();
    return 0;
}

static int timestamp(int stream) {
    AVStream *s=file->streams[stream];
    if(frame->best_effort_timestamp==AV_NOPTS_VALUE) return -1;
    int64_t t=frame->best_effort_timestamp;
    if(s->start_time!=AV_NOPTS_VALUE) t-=s->start_time;
    return av_rescale_q(t,s->time_base,(AVRational){1,1000});
}

/* The virtio sound driver resets its stream on every open. UI cues and
 * video must therefore share one 48 kHz stereo S16 descriptor. */
int nsh_pcm_send(const uint8_t *buffer,int bytes) {
    int sent=0;
    if(pcm==-1) {
        int config[]={16,48000,2,1024,3,1024,0};
        pcm=open("/dev/sound0",O_RDWR);
        if(pcm<0 || control(0xf0,config,sizeof(config)) || control(0xf2,NULL,0)) {
            silence();
            return 0;
        }
    }
    while(pcm>=0 && sent<bytes) {
        int left=bytes-sent;
        int n=write(pcm,buffer+sent,left>4096?4096:left);
        if(n<=0) break;
        sent+=n;
    }
    return sent;
}

static void sound(int target,int volume) {
    static int16_t samples[8192*2];
    uint8_t *buffer=(uint8_t *)samples;
    int frames=swr_convert(resample,&buffer,8192,(const uint8_t **)frame->extended_data,frame->nb_samples);
    if(frames<=0) return;
    int t=timestamp(ai), sent=0, peak=0;
    if(volume>0 && (t<0 || t>=target-150)) {
        for(int i=0;i<frames*2;i++) {
            samples[i]=samples[i]*volume/100;
            int level=samples[i]<0?-samples[i]:samples[i];
            if(level>peak) peak=level;
        }
        sent=nsh_pcm_send(buffer,frames*4);
    }
    if(nsh_gallery_test()) printf("NSH_PCM pts=%d samples=%d sent=%d peak=%d\n",t,frames,sent,peak);
}

static int convert(void) {
    if(!image || image->w!=frame->width || image->h!=frame->height) {
        if(image) graph_free(image);
        image=graph_new(NULL,frame->width,frame->height);
        if(!image) return 0;
    }
    scale=sws_getCachedContext(scale,frame->width,frame->height,frame->format,
          image->w,image->h,AV_PIX_FMT_BGRA,SWS_FAST_BILINEAR,NULL,NULL,NULL);
    uint8_t *dst[4]={(uint8_t *)image->buffer};
    int stride[4]={image->w*4};
    return scale && sws_scale(scale,(const uint8_t *const *)frame->data,frame->linesize,
                              0,frame->height,dst,stride)==image->h;
}

int nsh_video_frame(int target,int x,int y,int w,int h,int volume) {
    if(!file || target<0 || volume>100 || volume<0) return 0;
    if(!volume && pcm>=0) silence();
    if(target<last_request || target-last_request>1000) {
        if(av_seek_frame(file,-1,(int64_t)target*1000,AVSEEK_FLAG_BACKWARD)<0) return 0;
        /* The EwokOS FFmpeg port can have no BSF context. Its flush
         * path dereferences a null BSF, so reopen on discontinuities. */
        avcodec_free_context(&video);
        video=decoder(vi);
        if(!video) goto seek_error;
        if(audio) {
            avcodec_free_context(&audio);
            audio=decoder(ai);
            if(!audio) goto seek_error;
            swr_close(resample);
            if(swr_init(resample)<0) goto seek_error;
        }
        silence();
        pts=-1; eof=0;
    }
    last_request=target;
    for(int budget=0; !eof && pts<target && budget<512; budget++) {
        int result=av_read_frame(file,packet);
        if(result<0 && result!=AVERROR_EOF) return 0;
        eof=result<0;
        AVCodecContext *ctx=eof || packet->stream_index==vi ? video :
                             packet->stream_index==ai ? audio : NULL;
        if(ctx) {
            result=avcodec_send_packet(ctx,eof?NULL:packet);
            if(result<0) {av_packet_unref(packet); return 0;}
            while((result=avcodec_receive_frame(ctx,frame))>=0) {
                if(ctx==audio) sound(target,volume);
                else {
                    int t=timestamp(vi);
                    pts=t>=0?t:target;
                    if((pts>=target || eof || pts+100>=duration) && !convert()) {
                        av_frame_unref(frame);
                        av_packet_unref(packet);
                        return 0;
                    }
                }
                av_frame_unref(frame);
            }
            if(result!=AVERROR(EAGAIN) && result!=AVERROR_EOF) {
                av_packet_unref(packet);
                return 0;
            }
        }
        av_packet_unref(packet);
    }
    if(!image) return 0;
    if(nsh_gallery_test()) printf("NSH_VIDEO ms=%d pts=%d volume=%d\n",target,pts,volume);
    nsh_video_blit(image,x,y,w,h);
    return 1;
seek_error:
    nsh_video_close();
    return 0;
}
