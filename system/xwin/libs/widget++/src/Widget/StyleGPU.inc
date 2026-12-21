// Included within namespace Ewok. Keep the public counters available on
// CPU-only platforms, so benchmark binaries use one interface everywhere.
static unsigned gpuCounts[7];
extern "C" void widget_gpu_stats(unsigned* values) {
	if(values) for(unsigned i=0;i<7;i++)
		values[i]=__atomic_load_n(gpuCounts+i,__ATOMIC_RELAXED);
}

#ifdef WIDGET_A690
#include "../../shaders/style_blob.h"

struct StyleGPU {
	int program, paramId, uniformId;
	uint32_t* params;
	uint32_t* uniforms;
	bool busy, disabled;
};
static StyleGPU gpu={-1,-1,-1,nullptr,nullptr,false,false};
static void styleGpuRelease() {
	if(gpu.program>=0) {
		g2d_cl_program_free_req_t req;
		g2d_cl_program_free_req_init(&req,gpu.program);
		g2d_cl_program_free(&req);
		gpu.program=-1;
	}
	if(gpu.params) g2d_shm_free(gpu.params);
	if(gpu.uniforms) g2d_shm_free(gpu.uniforms);
	gpu.params=gpu.uniforms=nullptr;
}

static int styleGpuInit() {
	if(gpu.disabled) return -1;
	if(gpu.program>=0) return 0;
	// Blob memory is reusable for parameters after synchronous program upload.
	gpu.disabled=true;
	if(has_g2d()!=0 ||
		g2d_shm_alloc(widget_style_blob_len,&gpu.paramId,&gpu.params)!=0) return -1;
	memcpy(gpu.params,widget_style_blob,widget_style_blob_len);
	g2d_cl_program_req_t upload;
	g2d_cl_program_req_init(&upload,g2d_canvas(gpu.paramId,widget_style_blob_len,
		widget_style_blob_len/4,1));
	gpu.program=g2d_cl_program(&upload);
	g2d_quiesce_on_fault(gpu.program);
	if(gpu.program<0 || g2d_shm_alloc(48,&gpu.uniformId,&gpu.uniforms)!=0 ||
		atexit(styleGpuRelease)!=0) {
		int error=gpu.program<0?gpu.program:-1;
		styleGpuRelease();
		return error;
	}
	gpu.disabled=false;
	return 0;
}

static bool styleGpu(graph_t* g, const grect_t& r, const Style& s, const Style::Frame& f,
		grect_t bounds, float cx,float cy,float cs,float sn,float tx,float ty,float k,
		float radius,float blur,float spread,bool shadow,bool simple) {
	if(bounds.w<=0 || bounds.h<=0) return true;
	if(g->shm_id<=0 || g->w<=0 || g->h<=0 || g->w>16384 || g->h>16384 ||
			bounds.x<0 || bounds.y<0 || bounds.x>g->w-bounds.w || bounds.y>g->h-bounds.h ||
			__atomic_test_and_set(&gpu.busy,__ATOMIC_ACQUIRE)) {
		__atomic_fetch_add(gpuCounts+5,1,__ATOMIC_RELAXED);
		return false;
	}
	int rc=styleGpuInit();
	if(!rc) {
		uint32_t* p=gpu.params;
		float geometry[]={cx,cy,cs,sn,tx,ty,k,radius,blur,spread};
		memcpy(p,geometry,sizeof geometry);
		p[10]=s.hasBackground?s.background:0;
		p[11]=s.from; p[12]=s.to; p[13]=s.via; p[14]=s.stop;
		float offset[]={(float)s.shadowX,(float)s.shadowY};
		memcpy(p+15,offset,sizeof offset);
		p[17]=s.hasShadowColor?s.shadowColor:0x50000000;
		p[18]=s.hasBorderColor?s.borderColor:0xff000000;
		int args[]={g->w,g->h,r.w,r.h,bounds.x,bounds.y,bounds.w,bounds.h,
			s.hasGradient()?s.gradient:-1,
			(s.hasVia?1:0)|(shadow?2:0)|(s.insetShadow?4:0)|(simple?8:0),
			f.opacity<0||f.opacity>100?100:f.opacity,simple?0:s.borderWidth};
		memcpy(gpu.uniforms,args,sizeof args);
		g2d_cl_dispatch_req_t req;
		g2d_cl_dispatch_req_init(&req,gpu.program,(bounds.w+15)/16,(bounds.h+7)/8,1,128);
		req.num_args=2;
		req.args[0]=g2d_canvas(gpu.paramId,19*4,19,1);
		req.args[1]=g2d_canvas(g->shm_id,g->w*g->h*4,g->w,g->h);
		req.num_uniforms=12;
		req.unif=g2d_canvas(gpu.uniformId,48,12,1);
		// Preserve painter ordering with CPU text and primitives on this surface.
		rc=g2d_cl_dispatch(&req);
		if(rc==G2D_ERR_TIMEOUT || rc==G2D_ERR_MMU_FAULT) {
			// A submitted job may still be writing directly into the xwin
			// surface. Older g2dclient versions log and return here. Do not
			// release, replay or reuse its buffers without a reset fence.
			__atomic_store_n(gpuCounts+6,(unsigned)-rc,__ATOMIC_RELAXED);
			slog("Widget++ GPU fault %d, retaining surface until reboot\n",rc);
			for(;;) sleep(60);
		}
	}
	if(!rc) {
		bool transform=f.rotate||f.scale!=100||f.skewX||f.skewY||f.translateX||f.translateY;
		bool flags[]={true,s.hasGradient(),shadow,transform,s.animation>0||s.duration>0};
		for(unsigned i=0;i<5;i++) if(flags[i])
			__atomic_fetch_add(gpuCounts+i,1,__ATOMIC_RELAXED);
	} else {
		__atomic_fetch_add(gpuCounts+5,1,__ATOMIC_RELAXED);
		__atomic_store_n(gpuCounts+6,(unsigned)-rc,__ATOMIC_RELAXED);
	}
	__atomic_clear(&gpu.busy,__ATOMIC_RELEASE);
	return !rc;
}
#endif
