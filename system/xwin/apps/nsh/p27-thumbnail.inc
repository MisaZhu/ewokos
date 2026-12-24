/* Files-only retained images. Cache reduced pixels (including negative
 * results), never the source buffer or file descriptor. The directory
 * generation belongs to the key, so Refresh invalidates replaced images. */
#include <fcntl.h>
#include <png.h>
#include <strings.h>
#include <ewoksys/fsinfo.h>

enum { THUMB_SIDE=112, THUMB_COUNT=40, THUMB_BYTES=2*1024*1024 };
typedef struct {
    char key[FS_FULL_NAME_MAX+12];
    graph_t *image;
    uint64_t age;
} thumbnail_t;
static thumbnail_t thumbnails[THUMB_COUNT];
static uint64_t thumb_age;

static void clear_thumbnails(void) {
    for(int i=0;i<THUMB_COUNT;++i) {
        if(thumbnails[i].image)graph_free(thumbnails[i].image);
        thumbnails[i]=(thumbnail_t){0};
    }
}

static bool thumb_size(unsigned w,unsigned h) {
    return w && h && w<=4096 && h<=4096 && w*h<=2*1024*1024;
}

/* Walk JPEG segments up to the frame before the decoder allocates memory.
 * Skip APP/COM metadata as a whole, even if it contains another JPEG. */
static bool thumb_jpeg(const uint8_t *buf,unsigned n) {
    if(n<4 || buf[0]!=255 || buf[1]!=216)return false;
    unsigned i=2;
    while(i<n && buf[i]==255) {
        while(i<n && buf[i]==255)i++;
        if(n-i<3)return false;
        unsigned marker=buf[i++],len=(buf[i]<<8)|buf[i+1];
        if(len<2 || len>n-i)return false;
        if(marker==0xc0 || marker==0xc1 || marker==0xc2)
            return len>=11 && thumb_size((buf[i+5]<<8)|buf[i+6],(buf[i+3]<<8)|buf[i+4]);
        if(marker!=0xc4 && marker!=0xdb && marker!=0xdd && marker!=0xfe &&
           (marker<0xe0 || marker>0xef))return false;
        i+=len;
    }
    return false;
}

static graph_t *thumb_decode(const uint8_t *buf,unsigned n,bool png) {
    if(!png)return thumb_jpeg(buf,n) ?
        graph_image_new_from_data(GRAPH_IMAGE_TYPE_JPEG,buf,n):NULL;
    png_image info={.version=PNG_IMAGE_VERSION};
    graph_t *g=NULL;
    if(png_image_begin_read_from_memory(&info,buf,n) && thumb_size(info.width,info.height)) {
        info.format=PNG_FORMAT_BGRA;
        g=graph_new(NULL,info.width,info.height);
        if(g && (!g->buffer || !png_image_finish_read(&info,NULL,g->buffer,0,NULL))) {
            graph_free(g);
            g=NULL;
        }
    }
    png_image_free(&info);
    return g;
}

static graph_t *thumb_load(const char *path) {
    const char *home=getenv("HOME");
    if(!home || *home!='/')home="/home/misa";
    size_t base=strlen(home),len=strlen(path);
    if(base<2 || len<=base+1 || len>=FS_FULL_NAME_MAX ||
       strncmp(home,path,base) || path[base]!='/')return NULL;
    const char *ext=strrchr(path,'.');
    if(!ext)return NULL;
    bool png=!strcasecmp(ext,".png");
    if(!png && strcasecmp(ext,".jpg") && strcasecmp(ext,".jpeg"))return NULL;

    char name[FS_FULL_NAME_MAX];
    memcpy(name,path,len+1);
    fsinfo_t entry;
    for(char *start=name+1;;) {
        char *end=strchr(start,'/');
        if(end)*end=0;
        if(!*start || !strcmp(start,".") || !strcmp(start,"..") ||
           strlen(start)>=FS_NODE_NAME_MAX || vfs_get_by_name(name,&entry))return NULL;
        if(!end)break;
        if(entry.type!=FS_TYPE_DIR)return NULL;
        *end='/';
        start=end+1;
    }
    if(entry.type!=FS_TYPE_FILE || entry.stat.size<=0 || entry.stat.size>THUMB_BYTES)return NULL;
    int fd=open(name,O_RDONLY|O_NONBLOCK|O_NOFOLLOW);
    if(fd<0)return NULL;
    fsinfo_t actual;
    unsigned n=entry.stat.size,used=0;
    uint8_t *buf=NULL;
    if(!vfs_get_by_fd(fd,&actual) && actual.type==FS_TYPE_FILE &&
       actual.node==entry.node && actual.stat.size==entry.stat.size)
        buf=malloc(n);
    while(buf && used<n) {
        int got=read(fd,buf+used,n-used);
        if(got<=0)break;
        used+=got;
    }
    close(fd);
    graph_t *g=used==n ? thumb_decode(buf,n,png):NULL;
    free(buf);
    if(!g)return NULL;
    int side=g->w>g->h ? g->w:g->h;
    if(side<=THUMB_SIDE)return g;
    int w=(g->w*THUMB_SIDE+side-1)/side,h=(g->h*THUMB_SIDE+side-1)/side;
    graph_t *small=graph_new(NULL,w,h);
    if(small && small->buffer)graph_blt_fit_cpu(g,0,0,g->w,g->h,small,0,0,w,h);
    else if(small) { graph_free(small); small=NULL; }
    graph_free(g);
    return small;
}

static graph_t *thumb_lookup(const char *key) {
    const char *path=strchr(key,':');
    if(!path || path==key || path-key>10 || strlen(key)>=sizeof(thumbnails[0].key))return NULL;
    thumbnail_t *slot=thumbnails;
    for(int i=0;i<THUMB_COUNT;i++) {
        thumbnail_t *item=thumbnails+i;
        if(!strcmp(key,item->key)) {
            item->age=++thumb_age;
            return item->image;
        }
        if(item->age<slot->age)slot=item;
    }
    if(slot->image)graph_free(slot->image);
    slot->age=++thumb_age;
    strcpy(slot->key,key);
    slot->image=thumb_load(path+1);
    return slot->image;
}

static void draw_thumbnail(graph_t *dst,int x,int y,int w,int h,const char *key,unsigned ink) {
    graph_t *src=thumb_lookup(key);
    if(!src) {
        if(w<10 || h<10)return;
        graph_rect(dst,x+w/8,y+h/8,w*3/4,h*3/4,ink);
        graph_line(dst,x+w/5,y+h*3/4,x+w/2,y+h*2/5,ink);
        graph_line(dst,x+w/2,y+h*2/5,x+w*4/5,y+h*3/4,ink);
        return;
    }
    int dw=w,dh=h;
    if(w*src->h>h*src->w)dw=(src->w*h+src->h-1)/src->h;
    else dh=(src->h*w+src->w-1)/src->w;
    graph_blt_fit_alpha_cpu(src,0,0,src->w,src->h,dst,x+(w-dw)/2,y+(h-dh)/2,dw,dh,255);
}
