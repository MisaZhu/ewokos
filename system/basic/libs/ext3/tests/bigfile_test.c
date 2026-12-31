#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#ifndef EXT3_SOURCE
#define EXT3_SOURCE "../src/ext3fs.c"
#endif
#include EXT3_SOURCE

static int imgfd=-1; static uint32_t dev_bs=1024;
void slog(const char* fmt, ...){(void)fmt;}
int32_t sd_set_block_size(uint32_t n){dev_bs=n;return 0;}
int32_t sd_set_max_sector_index(uint32_t n){(void)n;return 0;}
void sd_set_buffer_size(uint32_t n){(void)n;}
str_t* str_new(const char* s){str_t* p=calloc(1,sizeof(*p));p->cstr=strdup(s);p->len=strlen(s);p->max=p->len+1;return p;}
void str_free(str_t* s){if(s){free(s->cstr);free(s);}}
const char* vfs_dir_name(const char* f,char* r,uint32_t l){(void)f;strncpy(r,"/",l);return r;}
const char* vfs_file_name(const char* f,char* r,uint32_t l){strncpy(r,f,l);return r;}
static int32_t rd(int32_t b,void* buf){return pread(imgfd,buf,dev_bs,(off_t)b*dev_bs)==(ssize_t)dev_bs?0:-1;}
static int32_t wr(int32_t b,const void* buf){return pwrite(imgfd,buf,dev_bs,(off_t)b*dev_bs)==(ssize_t)dev_bs?0:-1;}
static int32_t rdb(int32_t b,void* buf,uint32_t c){size_t n=(size_t)c*dev_bs;return pread(imgfd,buf,n,(off_t)b*dev_bs)==(ssize_t)n?0:-1;}
static int32_t wrb(int32_t b,const void* buf,uint32_t c){size_t n=(size_t)c*dev_bs;return pwrite(imgfd,buf,n,(off_t)b*dev_bs)==(ssize_t)n?0:-1;}
static int32_t fl(void){return fsync(imgfd);}

static void fill(char* p, uint64_t off, size_t n){
    for(size_t i=0;i<n;i++){uint64_t x=off+i; p[i]=(char)((x*1315423911u)^(x>>9)^(x>>17));}
}
int main(int argc,char**argv){
    assert(argc>=2);
    imgfd=open(argv[1],O_RDWR); assert(imgfd>=0);
    int32_t probe=ext3_probe(rd); printf("probe=%d\n",probe);
    ext3_t fs; assert(ext3_init_ex2(&fs,rd,rdb,wr,wrb,fl,1<<20)==0);
    printf("mounted md=%u ext=%u 64=%u\n",fs.has_metadata_csum,fs.has_extents,fs.has_64bit);
    EXT3_INODE root; assert(ext3_node_by_ino(&fs,2,&root)==0);
    uint32_t ino=ext3_create_file(&fs,2,&root,(argc>=5?argv[4]:"big.bin"),0,0,0644); assert(ino>0);
    EXT3_INODE node; assert(ext3_node_by_ino(&fs,ino,&node)==0);
    uint64_t total=(argc>=3? (uint64_t)atoll(argv[2]):1200ULL)*1024*1024;
    size_t chunk=(argc>=4? (size_t)atoi(argv[3]):1024)*1024;
    char* buf=malloc(chunk); assert(buf);
    uint64_t off=0; int iter=0;
    while(off<total){
        size_t n=(total-off<chunk)?(size_t)(total-off):chunk;
        fill(buf,off,n);
        int32_t w=ext3_write_ino(&fs,ino,&node,buf,(int32_t)n,(off_t)off);
        if(w!=(int32_t)n){
            fprintf(stderr,"write short at off=%llu want=%zu got=%d\n",(unsigned long long)off,n,w);
            return 2;
        }
        off+=n; iter++;
        if((iter%32)==0){
            assert(ext3_put_node(&fs,ino,&node)==0);
            assert(ext3_commit(&fs)==0);
            printf("wrote %llu MiB\n",(unsigned long long)(off>>20)); fflush(stdout);
        }
    }
    assert(ext3_put_node(&fs,ino,&node)==0);
    assert(ext3_commit(&fs)==0);
    assert(ext3_node_by_ino(&fs,ino,&node)==0);
    printf("final size=%llu\n",(unsigned long long)ext3_inode_file_size(&node));
    assert(ext3_inode_file_size(&node)==total);

    // read back full chunks at selected offsets including >1GiB
    uint64_t offs[]={0, 512ULL*1024*1024, (1024ULL*1024*1024)-chunk, 1024ULL*1024*1024, (1024ULL*1024*1024)+chunk, total-chunk};
    for(unsigned k=0;k<sizeof(offs)/sizeof(offs[0]);k++){
        uint64_t o=offs[k];
        fill(buf,o,chunk);
        char* got=malloc(chunk); assert(got);
        int32_t r=ext3_read(&fs,&node,got,(int32_t)chunk,(off_t)o);
        if(r!=(int32_t)chunk || memcmp(got,buf,chunk)!=0){
            fprintf(stderr,"read mismatch at off=%llu rd=%d\n",(unsigned long long)o,r);
            for(size_t i=0;i<chunk;i++) if(got[i]!=buf[i]){fprintf(stderr,"first diff +%zu got %02x want %02x\n",i,(unsigned char)got[i],(unsigned char)buf[i]);break;}
            return 3;
        }
        free(got);
    }
    printf("readback OK\n");
    // sample read via ext3_read across 1GiB boundary
    free(buf);
    ext3_quit(&fs); close(imgfd);
    printf("BIGFILE PASS\n");
    return 0;
}
