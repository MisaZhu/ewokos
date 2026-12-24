#include <assert.h>
#include <stdlib.h>
#include "../xgpu.c"
uint64_t x_now_us(void) { return 0; }
void x_phase(unsigned phase, uint64_t start) { (void)phase; (void)start; }

/* No-op device acceptance must suppress a second software blend. Declines
 * exercise the actual clipped software path. */
static int accept, no_shm, no_heap, expected_radius=16;
static uint32_t version=690;
static int enabled;
int g2d_get_version(uint32_t* v) { *v=version; return 0; }
void graph_g2d_small_blits(int mode) { enabled=mode; }

int graph_g2d_avaliable(graph_t* g) { return g->shm_id>0 ? 0 : -1; }
int graph_blt_alpha_g2d(graph_t* src,int sx,int sy,int sw,int sh,
        graph_t* dst,int dx,int dy,int dw,int dh,uint8_t alpha) {
    assert(!sx && !sy && sw==src->w && sh==src->h && alpha==255);
    assert(dx>=0 && dy>=0 && dx+dw<=dst->w && dy+dh<=dst->h);
    return accept ? 0 : -1;
}
graph_t* graph_new(uint32_t* data,int w,int h) {
    if(no_heap) return NULL;
    graph_t* p=calloc(1,sizeof(*p));
    p->buffer=calloc(w*h,sizeof(uint32_t));
    p->w=w; p->h=h;
    return p;
}
graph_t* graph_new_shm(int w,int h) {
    if(no_shm) return NULL;
    graph_t* p=graph_new(NULL,w,h);
    p->shm_id=1;
    return p;
}
void graph_free(graph_t* p) { if(!p) return; free(p->buffer); free(p); }
int graph_blt_g2d(graph_t* src,int sx,int sy,int sw,int sh,graph_t* dst,int dx,int dy,int dw,int dh) {
    assert(sw==dw && sh==dh);
    for(int i=0;i<dh;i++) memcpy(dst->buffer+i*dst->w,src->buffer+i*src->w,4*dw);
    return 0;
}
int graph_blt_routed(graph_t* src,int sx,int sy,int sw,int sh,graph_t* dst,int dx,int dy,int dw,int dh) {
    return graph_blt_g2d(src,sx,sy,sw,sh,dst,dx,dy,dw,dh)==0;
}
int graph_blt_alpha_routed(graph_t* src,int sx,int sy,int sw,int sh,graph_t* dst,int dx,int dy,int dw,int dh,uint8_t a) {
    return graph_blt_alpha_g2d(src,sx,sy,sw,sh,dst,dx,dy,dw,dh,a)==0;
}
str_t* str_new(const char* s){ return NULL; }
void str_add(str_t* s,const char* t){}
char* str_detach(str_t* s){ return NULL; }
int graph_gaussian_blur_g2d(graph_t* g,int x,int y,int w,int h,int radius) {
    assert(g->w%16==0 && w<=g->w && h==g->h && radius==expected_radius);
    if(!accept) return -1;
    graph_gaussian_blur(g,x,y,w,h,radius);
    return 0;
}
void graph_gaussian_blur(graph_t* g,int x,int y,int w,int h,int radius) {

    for(int j=0;j<h;j++)
        for(int i=0;i<w;i++) {
            assert(g->buffer[j*g->w+i]==j*w+i);
            g->buffer[j*g->w+i]++;
        }

}
void graph_scale_fit_tof_cpu(graph_t* src,graph_t* dst) {
    assert(src->w==dst->w && src->h==dst->h);
    memcpy(dst->buffer,src->buffer,src->w*src->h*4);
}
void graph_scale_tof_smooth(graph_t* src,graph_t* dst,float scale) { graph_scale_fit_tof_cpu(src,dst); }
int main(void) {
    x_gpu_init();
    assert(enabled);
    x_gpu_small(false); assert(!enabled);
    x_gpu_small(true); assert(enabled);
    uint32_t src[]={0,0xffff0000,0xff00ff00,0x800000ff}, out[24]={0};
    graph_t a={.buffer=src,.w=2,.h=2,.shm_id=1}, b={.buffer=out,.w=6,.h=4,.shm_id=2};
    accept=1;
    x_stretch(X_ZOOM,&a,&b,(grect_t){0,0,6,4});
    assert(routes[X_ZOOM].device==1 && out[3]==0);
    x_stretch(X_PREVIEW,&a,&b,(grect_t){-2,-1,6,4});
    assert(routes[X_PREVIEW].local==1 && out[0]==0 && out[1]==src[1]);
    assert(out[6]==src[2] && out[7]==0x7f0000ff && out[4]==0 && out[18]==0);
    accept=0;
    x_stretch(X_MINIMIZE,&a,&b,(grect_t){0,0,6,4});
    assert(routes[X_MINIMIZE].local==1 && out[23]==0x7f0000ff);
    for(int mode=0;mode<3;mode++)
        for(int w=2;w<=65;w++) {
            accept=mode==0; no_shm=mode==2;
            graph_t* g=x_scratch(w,11);
            for(int i=0;i<w*11;i++) g->buffer[i]=i;
            assert(x_frost(X_GLASS_BLUR,g,g,w,11,5));
            for(int i=0;i<w*11;i++) assert(g->buffer[i]==i+1);
            graph_free(g);
        }
    assert(routes[X_GLASS_BLUR].device==64 && routes[X_GLASS_BLUR].local==128);
    no_shm=0; accept=1;
    graph_t* g=x_scratch(32,11);
    expected_radius=32;
    for(int i=0;i<32*11;i++) g->buffer[i]=i;
    assert(x_frost(X_OVERVIEW_BLUR,g,g,4,2,4));
    version=123; x_gpu_init(); assert(!enabled);
    expected_radius=20;
    for(int i=0;i<32*11;i++) g->buffer[i]=i;
    assert(x_frost(X_GLASS_BLUR,g,g,8,3,5));
    graph_free(g);
    no_heap=1;
    assert(!x_frost(X_OVERVIEW_BLUR,&a,&b,4,4,4));
    puts("PASS: stretch routing, clipping, alpha, pitch/staging, SHM and allocation failures");
    return 0;
}
