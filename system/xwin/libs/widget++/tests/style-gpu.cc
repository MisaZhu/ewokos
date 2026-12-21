// make -C tests -f style-gpu.mk after building Widget++ for 8gen3.
// Off-screen differential test. Heap graph forces CPU reference shading.
#include <Widget/Widget.h>
#include <stdio.h>
using namespace Ewok;

static const int W=163, H=117;
static uint32_t cpuPixels[W*H];
static int compare(graph_t* device, graph_t* cpu, int mode) {
	grect_t r={24,20,110,73};
	Style s{};
	s.radius=13; s.opacity=100;
	s.hasFrom=s.hasTo=s.hasVia=true;
	s.from=0xe0ff1010; s.via=0xff30e022; s.to=0x100000ff;
	s.gradient=mode%10;
	s.stop=80;
	s.hasBorderColor=true;
	s.borderColor=0xffd0d0ff; s.borderWidth=2;
	s.shadow=9; s.shadowX=4; s.shadowY=1; s.shadowSpread=1;
	s.insetShadow=(mode&1)!=0;
	s.animation=mode>=10?1+mode%4:0;
	s.scale=100;
	auto f=s.sample(137,r.w,r.h);
	if(mode==17) f.skewX=15;
	for(int i=0;i<W*H;i++)
		cpuPixels[i]=device->buffer[i]=(i&1)?0xff455667:0;
	graph_t* targets[]={cpu,device};
	for(auto* g:targets) {
		graph_set_clip(g,31,9,119,99);
		if(mode<10) styleGradient(g,r,s.radius,s);
		else styleBox(g,r,s,f);
	}
	int bad=0, clipped=0, maxError=0;
	for(int i=0;i<W*H;i++) {
		uint32_t a=cpuPixels[i], b=device->buffer[i];
		if(a==b) continue;
		if(i%W<31 || i%W>=150 || i/W<9 || i/W>=108) ++clipped;
		int delta=0;
		for(int shift=0;shift<32;shift+=8) {
			int v=int((a>>shift)&255)-int((b>>shift)&255);
			if(v<0) v=-v;
			if(v>delta) delta=v;
		}
		if(delta>maxError) maxError=delta;
		if(delta>2) {
			if(!bad) printf("first case=%d x=%d y=%d cpu=%08x gpu=%08x\n",mode,i%W,i/W,a,b);
			++bad;
		}
	}
	printf("case=%d maxDelta=%d beyond2=%d clippedWrites=%d\n",mode,maxError,bad,clipped);
	return bad || clipped;
}

int main() {
	graph_t cpu;
	graph_init(&cpu,cpuPixels,W,H);
	graph_t* gpu=graph_new_shm(W,H);
	if(!gpu) return 2;
	int failed=0;
	for(int i=0;i<20;i++) failed+=compare(gpu,&cpu,i);
	unsigned c[7];
	widget_gpu_stats(c);
	printf("dispatch=%u gradient=%u shadow=%u transform=%u animation=%u fallback=%u err=%u failed=%d\n",
		c[0],c[1],c[2],c[3],c[4],c[5],c[6],failed);
	graph_free(gpu);
	return failed || c[0]!=20 || c[5]!=20 || c[6]!=0;
}
