// Run after generating shaders.inc. Use -I<ARCH> and -idirafter <EwokOS includes>.
#include "../shader_cpu.cpp"
#include <assert.h>
#include <stdio.h>

// This standalone test exercises only the C++ acceleration path.
// Cargo and test_nsh_wgsl.py exercise the interpreter.
extern "C" bool wgsl_prepare(void **,const char *,const float *,float,float){return false;}
extern "C" bool wgsl_pixel(void *,float,float,float *){return false;}

int main(){
    uint32_t pixels[80*60]={};
    graph_t g={pixels,80,60,{2,4,68,50},false,0};
    int box[]={0,0,80,60,0,1};
    float v[1026]={0,0,1,0,0,1,0,1,0,1,0,0,1,1,0.5f,0.5f};
    assert(shade_surface(&g,"uncompiled",box,v)==-1);
    assert(shade_surface(&g,GLOW::source,box,v)==1);
    assert(pixels[5]==0 && pixels[59*80+40]==0 && pixels[10*80+70]==0);
    auto &middle=pixels[30*80+40];
    auto previous=middle;
    assert((previous>>24)==255);
    v[14]=0.01f;
    shade_surface(&g,GLOW::source,box,v);
    assert(middle!=previous);
    previous=middle;
    v[0]=4;
    shade_surface(&g,GLOW::source,box,v);
    assert(middle!=previous);
    auto sample=pixels[20*80+10];
    for(auto &p:programs){
        v[1]=1;
        assert(shade_surface(&g,p.source,box,v)==1);
        assert((middle>>24)==255);
    }
    assert(sample!=pixels[20*80+10]);
    v[1]=0;
    assert(shade_surface(&g,WIPE::source,box,v)==1);
    assert(middle==history.pixels[30*80+40]);
    puts("Eight WGSL kernels, clip, pointer, time and transition checks passed");
}
