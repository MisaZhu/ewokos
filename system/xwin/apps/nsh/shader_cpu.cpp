// NSH software shader backend. No guest source is executed as native code.
// Accelerate exact bundled programs, interpret all other sources via Naga.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <graph/graph.h>

namespace {
using f32 = float;
struct vec2f {
    float x,y;
    vec2f(float v=0):x(v),y(v){}
    vec2f(float a,float b):x(a),y(b){}
};
struct vec3f {
    float x,y,z;
    vec3f(float v=0):x(v),y(v),z(v){}
    vec3f(float a,float b,float c):x(a),y(b),z(c){}
};
struct vec4f {
    float x,y,z,a;
    vec4f(float x=0,float y=0,float z=0,float a=0):x(x),y(y),z(z),a(a){}
    vec4f(vec3f c,float v):x(c.x),y(c.y),z(c.z),a(v){}
    vec3f rgb() const {return {x,y,z};}
};
struct vec2u {uint32_t x,y;};
vec2u bits(vec2f p) {return {uint32_t(int32_t(p.x)),uint32_t(int32_t(p.y))};}
#define BINARY(op) \
    inline vec2f operator op(vec2f a,vec2f b){return {a.x op b.x,a.y op b.y};} \
    inline vec3f operator op(vec3f a,vec3f b){return {a.x op b.x,a.y op b.y,a.z op b.z};}
BINARY(+)
BINARY(-)
BINARY(*)
BINARY(/)
#undef BINARY
vec3f operator-(vec3f a){return {-a.x,-a.y,-a.z};}
vec3f &operator+=(vec3f &a,vec3f b){return a=a+b;}
vec3f &operator*=(vec3f &a,vec3f b){return a=a*b;}
float dot(vec2f a,vec2f b){return a.x*b.x+a.y*b.y;}
float dot(vec3f a,vec3f b){return a.x*b.x+a.y*b.y+a.z*b.z;}
template<class V> float length(V v){return sqrtf(dot(v,v));}
float min(float a,float b){return a<b?a:b;}
float max(float a,float b){return a>b?a:b;}
vec2f min(vec2f a,vec2f b){return {min(a.x,b.x),min(a.y,b.y)};}
float clamp(float v,float a,float b){return min(max(v,a),b);}
float step(float a,float b){return b<a?0:1;}
float smoothstep(float a,float b,float x){
    float t=clamp((x-a)/(b-a),0,1);
    return t*t*(3-2*t);
}
float mix(float a,float b,float t){return a+(b-a)*t;}
vec3f mix(vec3f a,vec3f b,float t){return a+(b-a)*t;}
vec4f mix(vec4f a,vec4f b,float t){return {mix(a.rgb(),b.rgb(),t),mix(a.a,b.a,t)};}
float floor(float v){return floorf(v);}
vec2f floor(vec2f v){return {floorf(v.x),floorf(v.y)};}
template<class V> V fract(V v){return v-floor(v);}
float abs(float a){return fabsf(a);}
float sin(float a){return sinf(a);}
float cos(float a){return cosf(a);}
float exp(float a){return expf(a);}
float pow(float a,float b){return powf(a,b);}
vec3f cos(vec3f v){return {cosf(v.x),cosf(v.y),cosf(v.z)};}
vec3f exp(vec3f v){return {expf(v.x),expf(v.y),expf(v.z)};}

struct Parameters {vec2f size; float scale,time,progress;};
uint32_t channel(float v){return unsigned(clamp(v,0,1)*255+0.5f);}
uint32_t pack(vec4f c){return channel(c.a)<<24|channel(c.x)<<16|channel(c.y)<<8|channel(c.z);}
struct Image {
    int w,h;
    uint32_t *pixels;
    vec4f sample(vec2f uv) const {
        int x=int(clamp(uv.x*w,0,w-1)),y=int(clamp(uv.y*h,0,h-1));
        unsigned c=pixels[y*w+x];
        return {((c>>16)&255)/255.f,((c>>8)&255)/255.f,(c&255)/255.f,(c>>24)/255.f};
    }
};
// The JS context is single-threaded. These snapshots live only in the app.
Image content={},history={};
vec4f sample_content(vec2f uv){return content.sample(uv);}
vec4f sample_to(vec2f uv){return content.sample(uv);}
vec4f sample_from(vec2f uv){return history.sample(uv);}

extern "C" bool wgsl_prepare(void **cache,const char *src,const float *args,float w,float h);
extern "C" bool wgsl_pixel(void *cache,float x,float y,float *out);
extern "C" void wgsl_sample(unsigned index,float x,float y,float *out){
    const Image &img=index==5?history:content;
    vec4f c;
    if(img.pixels && x>=0 && x<=1 && y>=0 && y<=1)c=img.sample({x,y});
    out[0]=c.x;out[1]=c.y;out[2]=c.z;out[3]=c.a;
}
struct Interpreter { void *cache; };
bool evaluate(Interpreter &vm,vec2f uv,vec4f &color){
    float rgba[4];
    if(!wgsl_pixel(vm.cache,uv.x,uv.y,rgba))return false;
    color={rgba[0],rgba[1],rgba[2],rgba[3]};
    return true;
}
template<class K> bool evaluate(K &shader,vec2f uv,vec4f &color){
    color=shader.shade(uv);
    return true;
}
struct Surface {
    Parameters params;
    graph_t *target;
    int x,y,w,h,r,block;
    template<class K> bool draw(K &shader){
        const grect_t &c=target->clip;
        int l=max(max(c.x,0)-x,0),t=max(max(c.y,0)-y,0);
        int right=min(min(c.x+c.w,target->w)-x,w);
        int bottom=min(min(c.y+c.h,target->h)-y,h);
        for(int j=t/block*block;j<bottom;j+=block){
            for(int i=l/block*block;i<right;i+=block){
                vec2f uv((i+block*.5f)/w,(j+block*.5f)/h);
                vec4f color;
                if(!evaluate(shader,uv,color))return false;
                unsigned pixel=pack(color);
                for(int b=max(j,t);b<min(j+block,bottom);++b){
                    auto line=target->buffer+(y+b)*target->w;
                    for(int a=max(i,l);a<min(i+block,right);++a){
                        int dx=max(r-min(a,w-a-1),0),dy=max(r-min(b,h-b-1),0);
                        if(dx*dx+dy*dy<=r*r)line[x+a]=pixel;
                    }
                }
            }
        }
        return true;
    }
};
struct Program {const char *source;void (*draw)(Surface&,const float*);};
#include "shaders.inc"
}

static bool capture(Image &dst,const Surface &s) {
    if(dst.w!=s.w||dst.h!=s.h){
        auto pixels=static_cast<uint32_t*>(calloc(s.w*s.h,sizeof(uint32_t)));
        if(!pixels)return false;
        free(dst.pixels);
        dst={s.w,s.h,pixels};
    }
    int left=max(-s.x,0),right=min(s.target->w-s.x,s.w);
    if(left>=right)return false;
    for(int j=max(-s.y,0);j<min(s.target->h-s.y,s.h);++j)
        memcpy(dst.pixels+j*s.w+left,s.target->buffer+(j+s.y)*s.target->w+s.x+left,
               (right-left)*sizeof(uint32_t));
    return true;
}
extern "C" int shade_surface(graph_t *g,const char *source,int *box,float *args){
    if(!g)return 0;
    int x=box[0],y=box[1],w=box[2],h=box[3];
    if(w<1||h<1||w>4096||h>4096||x<-w||y<-h||x>=g->w||y>=g->h)return 0;
    Surface s={{{float(w),float(h)},1,args[0],args[1]},g,x,y,w,h,
               int(clamp(box[4],0,min(w,h)/2)),int(clamp(box[5],1,8))};
    if(strstr(source,"sample_")||strstr(source,"textureSample")){
        if(!capture(content,s))return -2;
        if(strstr(source,"sample_from") &&
           (s.params.progress>=1||history.w!=w||history.h!=h)) {
            return capture(history,s)?1:-2;
        }
    }
    for(auto &p:programs){
        if(strcmp(source,p.source))continue;
        p.draw(s,args+2);
        return 1;
    }
    static Interpreter vm={};
    if(!wgsl_prepare(&vm.cache,source,args,w,h))return -1;
    return s.draw(vm)?1:-1;
}
