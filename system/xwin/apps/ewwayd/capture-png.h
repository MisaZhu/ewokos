#pragma once
#include <zlib.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>

/* Feed RGB rows into a single deflate stream. One scratch row and a 32K
 * output block keep peak memory independent of image height. A negative fd
 * measures the exact same encoding path without persisting any pixels. */
typedef struct { int fd; unsigned bytes; } shot_sink_t;
static int shot_write(shot_sink_t *s,const unsigned char *data,unsigned n) {
    s->bytes+=n;
    if(s->fd<0) return 1;
    while(n) {
        int count=write(s->fd,data,n);
        if(count<=0 || (unsigned)count>n) return 0;
        data+=count;
        n-=count;
    }
    return 1;
}

static void shot_be(unsigned char *p,unsigned n) {
    p[0]=n>>24; p[1]=n>>16; p[2]=n>>8; p[3]=n;
}

static int shot_chunk(shot_sink_t *s,const char *tag,const unsigned char *data,unsigned n) {
    unsigned char header[8],check[4];
    shot_be(header,n);
    memcpy(header+4,tag,4);
    uLong crc=crc32(0,header+4,4);
    if(n) crc=crc32(crc,data,n);
    shot_be(check,crc);
    return shot_write(s,header,8) && shot_write(s,data,n) && shot_write(s,check,4);
}

static unsigned shot_png(int fd,const uint32_t *pixels,int pitch,int w,int h) {
    if(!pixels || w<1 || h<1 || pitch<w || w>16384 || h>16384) return 0;
    unsigned char header[13]={0,0,0,0,0,0,0,0,8,2};
    shot_be(header,w);
    shot_be(header+4,h);
    enum { BLOCK=32768 };
    unsigned char *row=malloc(1+3*w+BLOCK);
    if(!row) return 0;
    unsigned char *out=row+1+3*w;
    z_stream z={0};
    if(deflateInit(&z,1)!=Z_OK) { free(row); return 0; }
    shot_sink_t s={fd,0};
    int ok=shot_write(&s,(const unsigned char *)"\211PNG\r\n\032\n",8)
        && shot_chunk(&s,"IHDR",header,13);
    z.next_out=out; z.avail_out=BLOCK;
    for(int y=0;ok && y<h;y++) {
        row[0]=0;
        for(int x=0;x<w;x++) {
            uint32_t c=pixels[y*pitch+x];
            row[3*x+1]=c>>16; row[3*x+2]=c>>8; row[3*x+3]=c;
        }
        z.next_in=row; z.avail_in=1+3*w;
        int last=y==h-1;
        while(z.avail_in || last) {
            int ret=deflate(&z,last ? Z_FINISH:Z_NO_FLUSH);
            if(ret!=Z_OK && ret!=Z_STREAM_END) { ok=0; break; }
            if(!z.avail_out || ret==Z_STREAM_END) {
                if(!shot_chunk(&s,"IDAT",out,BLOCK-z.avail_out)) { ok=0; break; }
                z.next_out=out; z.avail_out=BLOCK;
            }
            if(ret==Z_STREAM_END) break;
        }
    }
    deflateEnd(&z);
    free(row);
    return ok && shot_chunk(&s,"IEND",NULL,0) ? s.bytes:0;
}
