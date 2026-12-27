#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <x++/X.h>
#include <unistd.h>
#include <stdlib.h>
#include <font/font.h>
#include <graph/graph_png.h>
#include <graph/graph_ex.h>
#include <ewoksys/ewokdef.h>
#include <ewoksys/sys.h>
#include <ewoksys/session.h>
#include <ewoksys/syscall.h>
#include <procinfo.h>

using namespace Ewok;

/* Max core legends per title row; extra cores wrap to the next row. */
static const uint32_t CORES_PER_ROW = 8;

/* Per-core color, generated instead of cycled from a small fixed table:
   golden-angle hue spacing spreads any core count (64 and beyond) evenly
   around the color wheel without repeats, fixed saturation keeps the set
   harmonious, and alternating brightness keeps neighboring cores distinct
   even when their hues land close. Keep in sync with xprocs' getColor(). */
static uint32_t coreColor(uint32_t i) {
	uint32_t hue = (i * 137508u) % 360000u; /* golden angle, millidegrees */
	uint32_t h = hue / 1000;
	uint32_t s = 200;
	uint32_t v = (i & 1) ? 158 : 225;
	uint32_t region = h / 60;
	uint32_t f = h * 256 / 60 - region * 256;
	uint32_t p = v * (256 - s) / 256;
	uint32_t q = v * (256 - s * f / 256) / 256;
	uint32_t t = v * (256 - s * (256 - f) / 256) / 256;
	uint32_t r, g, b;
	switch(region) {
		case 0: r = v; g = t; b = p; break;
		case 1: r = q; g = v; b = p; break;
		case 2: r = p; g = v; b = t; break;
		case 3: r = p; g = q; b = v; break;
		case 4: r = t; g = p; b = v; break;
		default: r = v; g = p; b = q; break;
	}
	return 0xff000000 | (r << 16) | (g << 8) | b;
}

/* Soft drop shadow shared by the legend swatch and label, the same tone
   the window manager uses for window shadows: it separates every core
   hue from the theme background without a plate behind the legend. */
static const uint32_t LEGEND_SHADOW = 0x88000000;

/* Legend cell advance: swatch gap (12) + widest label + shadow/gap room
   (8). drawTitle() and the window sizing in main() must share this so
   labels never collide regardless of font metrics. */
static int legendAdvance(uint32_t labelW) {
	return X::hidpiSize(12) + (int)labelW + X::hidpiSize(8);
}

class Cores : public Widget {
	static const uint32_t HEART_BIT_NUM = 64;
	uint32_t index;
	bool loop;
	sys_info_t sysInfo;
	sys_state_t sysState;
	/* Per-core history rows (HEART_BIT_NUM samples each), grown on demand:
	   the UI imposes no cap of its own on the reported core count. */
	uint32_t* coreData;
	uint32_t coreCap;

	// Memory monitoring data
	static const uint32_t DATA_POINTS = 64;
	uint32_t memData[DATA_POINTS];

	int x_off;
	int y_off_bottom;
	int y_off;

	// Memory colors
	const  uint32_t memColors[3] = {
		0xff000000, 
		0xff00ff00, // Free memory
		0xffff0000, // Used memory
	};
public:
	inline Cores() {
		index = 0;
		loop = false;
		x_off = X::hidpiSize(6);
		y_off = X::hidpiSize(18);
		y_off_bottom = X::hidpiSize(6);
		coreData = NULL;
		coreCap = 0;
		memset(memData, 0, sizeof(memData));
		memset(&sysInfo, 0, sizeof(sys_info_t));
		memset(&sysState, 0, sizeof(sys_state_t));
	}
	
	inline ~Cores() {
		if(coreData != NULL)
			free(coreData);
	}

	/* Managed RAM: kernel core + heap pages the allocator actually owns.
	   Firmware-reserved holes inside the usable span can never be
	   allocated and must not count as used. */
	uint64_t managedMemBytes() const {
		uint64_t span = sysInfo.allocable_phy_mem_top - sysInfo.allocable_phy_mem_base;
		uint64_t heap = sysState.allocable_ram;
		if(heap == 0 || heap > span)
			heap = span;
		uint64_t kernel_span = sysInfo.allocable_phy_mem_base - sysInfo.phy_offset;
		uint64_t core = sysState.kernel_ram ? sysState.kernel_ram : kernel_span;
		return core + heap;
	}

	/* Exact free capacity: whole-page list + split-page 1K chunks + kmalloc
	   free blocks (kmalloc pages come from the same general RAM). */
	uint64_t freeMemBytes() const {
		uint64_t free = (uint64_t)sysState.mem.free + sysState.free_1k + sysState.mem.kfree;
		uint64_t total = managedMemBytes();
		return (free > total) ? total : free;
	}

	/* Real per-core work load: task run time + kernel-on-behalf time.
	   The kernel excludes irq/lock overhead from core_kernels (reported
	   separately in sys_state_t.core_irqs), so an idle core reads ~0
	   instead of tick noise. core_*[] are fixed-capacity ABI slots;
	   cores beyond that capacity have no data and read as idle. */
	uint32_t coreLoad(uint32_t i) const {
		if(i >= MAX_CORE_NUM)
			return 0;
		uint64_t load = (uint64_t)sysInfo.core_procs[i] + sysInfo.core_kernels[i];
		return load > 1000000 ? 1000000 : (uint32_t)load;
	}

	void updateCores() {
		sys_get_sys_info(&sysInfo);
		syscall1(SYS_GET_SYS_STATE, (ewokos_addr_t)(uint64_t)&sysState);

		if(sysInfo.cores > coreCap) {
			uint32_t* p = (uint32_t*)realloc(coreData,
					(uint32_t)(sysInfo.cores * HEART_BIT_NUM * sizeof(uint32_t)));
			if(p == NULL)
				return;
			memset(p + coreCap*HEART_BIT_NUM, 0,
					(sysInfo.cores - coreCap)*HEART_BIT_NUM*sizeof(uint32_t));
			coreData = p;
			coreCap = sysInfo.cores;
		}

		for(uint32_t i=0; i<sysInfo.cores; i++) {
			coreData[i*HEART_BIT_NUM + index] = coreLoad(i);
		}

		// Update memory data
		uint64_t totalMem = managedMemBytes();
		uint64_t freeMem = freeMemBytes();
		uint64_t usedMem = (totalMem > freeMem) ? (totalMem - freeMem) : 0;
		uint32_t usedPercent = (totalMem > 0) ? (uint32_t)(usedMem * 100 / totalMem) : 0;

		memData[index] = usedPercent;

		index++;
		if(index >= HEART_BIT_NUM) {
			loop = true;
			index = 0;
		}
		update();
	}

protected:
	void drawTitle(graph_t* g, XTheme* theme, uint32_t i, uint32_t color, const grect_t& r) {
		uint32_t tw = 0, th = 0;
		font_text_size("100%", theme->getFont(), theme->basic.fontSize, &tw, &th);
		uint32_t col = i % CORES_PER_ROW;
		uint32_t row = i / CORES_PER_ROW;
		int x = r.x + col*legendAdvance(tw) + theme->basic.fontSize*5;
		int y = r.y + row*(theme->basic.fontSize + X::hidpiSize(4));

		/* Swatch and label both carry a drop shadow so every core hue stays
		   separated from the theme background. The swatch uses the blurred
		   box shadow (its geometry is identical for all cores, so the mask
		   cache serves every legend from one slot); the label gets an
		   offset shadow pass under the colored text. */
		int swatchY = y + ((int)theme->basic.fontSize - X::hidpiSize(10))/2;
		int sh = X::hidpiSize(3);
		graph_shadow(g, x, swatchY, X::hidpiSize(10)+sh, X::hidpiSize(10)+sh,
				(uint8_t)sh, LEGEND_SHADOW);
		graph_fill_rect(g, x, swatchY, X::hidpiSize(10), X::hidpiSize(10), color);

		char s[16];
		int32_t perc = coreLoad(i)/10000;
		if(perc > 100)
			perc = 100;
		snprintf(s, 15, "%d%%", perc);
		int tx = x + X::hidpiSize(12);
		int off = X::hidpiSize(1);
		graph_draw_text_font(g, tx+off, y+off, s, theme->getFont(), theme->basic.fontSize, LEGEND_SHADOW);
		graph_draw_text_font(g, tx, y, s, theme->getFont(), theme->basic.fontSize, color);
	}

	void drawChat(graph_t* g, uint32_t i, float xstep, float yzoom, uint32_t color, const grect_t& r) {
		int last_x = 0;
		int last_y = -1;
		uint32_t num = loop ? HEART_BIT_NUM:index;
		for(uint32_t j=0; j<num; j++) {
			uint32_t k = j;
			if(loop)
				k = j + index;
			if(k >= HEART_BIT_NUM)
				k -= HEART_BIT_NUM;

			int32_t perc = coreData[i*HEART_BIT_NUM + k] / 10000;
			if(perc > 100)
				perc = 100;

			int x = (j+1) * xstep;
			int y = r.h - y_off_bottom - yzoom*(perc); //percentage
			if(last_y < 0)
				last_y = y;

			graph_wline(g, r.x+x_off+last_x, r.y+last_y, r.x+x_off+x, r.y+y, X::hidpiSize(2), color);
			last_x = x;
			last_y = y;
		}
	}

	void drawBG(graph_t* g, XTheme* theme, float xstep, float yzoom, const grect_t& r, bool isMem = false) {
		uint32_t color = 0xffbbbbbb;
		uint32_t bgColor = 0xff888888;
		uint32_t w = xstep * (isMem ? DATA_POINTS : HEART_BIT_NUM);
		uint32_t h = yzoom * 100;

		graph_fill_rect(g, r.x + x_off, r.y + r.h - h - y_off_bottom,
				w, h, bgColor);

		uint32_t points = isMem ? DATA_POINTS : HEART_BIT_NUM;
		for(uint32_t i=0; i<=points; i++) {
			graph_line(g, r.x + x_off + i*xstep, r.y + r.h - y_off_bottom,
					r.x + x_off + i*xstep, r.y + r.h - y_off_bottom - h, color);
		}

		for(uint32_t i=0; i<=10; i++) {
			graph_line(g, r.x + x_off, r.y + r.h - y_off_bottom - i*10*yzoom,
				r.x + w + x_off, r.y + r.h - y_off_bottom - i*10*yzoom, color);
		}
	}

	/* get_mem_size_desc accepts the native address width on AArch64. */
	static const char* memSizeStr(uint64_t size, char* ret, uint32_t len) {
		if(size >= 1024ULL*1024*1024)
			snprintf(ret, len, "%u.%uG", (uint32_t)(size>>30),
					(uint32_t)(((size & 0x3FFFFFFFULL)*10)>>30));
		else if(size >= 1024*1024)
			snprintf(ret, len, "%uM", (uint32_t)(size>>20));
		else
			snprintf(ret, len, "%uK", (uint32_t)(size>>10));
		return ret;
	}

	void drawMemTitle(graph_t* g, XTheme* theme, const grect_t& r) {
		char s[64];
		uint64_t totalMem = managedMemBytes();
		uint64_t freeMem = freeMemBytes();
		uint64_t usedMem = (totalMem > freeMem) ? (totalMem - freeMem) : 0;
		uint32_t usedPercent = (totalMem > 0) ? (uint32_t)(usedMem * 100 / totalMem) : 0;

		char usedMemStr[32] = {0};
		memSizeStr(usedMem, usedMemStr, 31);
		char totalMemStr[32] = {0};
		memSizeStr(totalMem, totalMemStr, 31);

		snprintf(s, 63, "Mem: %s/%s (%u%%)", usedMemStr, totalMemStr, usedPercent);
		graph_draw_text_font(g, r.x + x_off, r.y - y_off_bottom + X::hidpiSize(2), s, theme->getFont(), theme->basic.fontSize, theme->basic.fgColor);
	}

	void drawMemGraph(graph_t* g, float xstep, float yzoom, const grect_t& r) {
		int last_x = 0;
		int last_y = -1;
		uint32_t num = loop ? DATA_POINTS : index;
		
		for(uint32_t j=0; j<num; j++) {
			uint32_t k = j;
			if(loop)
				k = j + index;
			if(k >= DATA_POINTS)
				k -= DATA_POINTS;

			int x = (j+1) * xstep;
			int usedY = r.h - y_off_bottom - yzoom * memData[k];
			
			if(last_y < 0)
				last_y = usedY;

			// Draw used memory line
			graph_wline(g, r.x+x_off+last_x, r.y+usedY, r.x+x_off+x, r.y+usedY, X::hidpiSize(2), memColors[2]);
			last_x = x;
			last_y = usedY;
		}
	}

	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_3d(g, r.x, r.y, r.w, r.h, theme->basic.bgColor, true);

		/* One title line per wrapped row of core legends. The extra lines
		   belong to the CPU part only: the window grows by exactly titleH
		   (see main), so both charts keep their single-row proportions and
		   the memory section is never squeezed by the wrapped titles. */
		uint32_t rows = (sysInfo.cores + CORES_PER_ROW - 1) / CORES_PER_ROW;
		if(rows == 0)
			rows = 1;
		int titleH = (rows-1)*(theme->basic.fontSize + X::hidpiSize(4));

		// Calculate layout: top part for CPU cores, bottom part for memory with 2px gap
		int cpuHeight = (r.h - titleH) * 3 / 5 + titleH;
		int memHeight = r.h - cpuHeight - X::hidpiSize(2); // 2px gap between CPU and memory parts

		// CPU cores part
		grect_t cpuRect = { r.x, r.y, r.w, cpuHeight };
		float cpuXStep = (cpuRect.w - x_off*2) / (float)HEART_BIT_NUM;
		float cpuYZoom = (cpuRect.h - y_off - titleH - y_off_bottom) / 100.0f;
		if(cpuYZoom <= 0.0)
			cpuYZoom = 1.0;
		if(cpuYZoom > 10.0)
			cpuYZoom = 10.0;

		drawBG(g, theme, cpuXStep, cpuYZoom, cpuRect, false);

		graph_draw_text_font(g, x_off, r.y, "cores:", theme->getFont(), theme->basic.fontSize, theme->basic.fgColor);
		if(sysInfo.cores > 0) {
			for(uint32_t i=0; i<sysInfo.cores; i++) {
				uint32_t color = coreColor(i);
				drawTitle(g, theme, i, color, cpuRect);
				drawChat(g, i, cpuXStep, cpuYZoom, color, cpuRect);
			}
		}

		// Memory part
		grect_t memRect = { r.x, r.y + cpuHeight, r.w, memHeight }; // 2px gap below CPU part
		float memXStep = (memRect.w - x_off*2) / (float)DATA_POINTS;
		float memYZoom = (memRect.h - y_off) / 100.0f;
		if(memYZoom <= 0.0)
			memYZoom = 1.0;
		if(memYZoom > 10.0)
			memYZoom = 10.0;

		drawBG(g, theme, memXStep, memYZoom, memRect, true);
		drawMemGraph(g, memXStep, memYZoom, memRect);
		drawMemTitle(g, theme, memRect);
	}

	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		updateCores();
	}
};


int main(int argc, char** argv) {
	X x;
	WidgetWin win;
	RootWidget* root = new RootWidget();
	win.setRoot(root);
	root->setType(Container::HORIZONTAL);
	root->setAlpha(false);
	

	Cores* cores = new Cores();
	root->add(cores);

	/* Size the window from the core count so every core's title label
	   stays fully visible: the per-core advance mirrors drawTitle().
	   Legends wrap at CORES_PER_ROW per row; extra rows grow the height. */
	sys_info_t si;
	memset(&si, 0, sizeof(si));
	sys_get_sys_info(&si);
	uint32_t ncores = si.cores;
	if(ncores == 0)
		ncores = 1;

	x_theme_t theme;
	memset(&theme, 0, sizeof(theme));
	if(X::getTheme(&theme) != 0 || theme.fontSize < 8)
		theme.fontSize = X::hidpiSize(12);

	font_t* font = X::getSysFont();
	uint32_t tw = 0, th = 0;
	font_text_size("100%", font, theme.fontSize, &tw, &th);

	uint32_t cols = (ncores > CORES_PER_ROW) ? CORES_PER_ROW : ncores;
	uint32_t rows = (ncores + CORES_PER_ROW - 1) / CORES_PER_ROW;
	uint32_t w = X::hidpiSize(6) + theme.fontSize*5 +
			(cols-1)*(uint32_t)legendAdvance(tw) +
			X::hidpiSize(12) + tw + X::hidpiSize(6);
	if(w < (uint32_t)X::hidpiSize(240))
		w = X::hidpiSize(240);
	uint32_t h = X::hidpiSize(120) + (rows-1)*(theme.fontSize + X::hidpiSize(4));

	/* Keep the window inside the screen; never wider than the desktop. */
	xscreen_info_t scr;
	if(X::getScreenInfo(scr) && scr.size.w > X::hidpiSize(8))
		if(w > (uint32_t)(scr.size.w - X::hidpiSize(8)))
			w = (uint32_t)(scr.size.w - X::hidpiSize(8));

	win.open(&x, -1, -1, -1, w, h, "xcores", XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT);
	win.setTimer(2);

	widgetXRun(&x, &win);	
	return 0;
}
