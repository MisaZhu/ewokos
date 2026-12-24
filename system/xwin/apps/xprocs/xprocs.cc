#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/Image.h>
#include <Widget/Blank.h>
#include <Widget/Label.h>
#include <Widget/LabelButton.h>
#include <Widget/SwitchButton.h>
#include <Widget/List.h>
#include <Widget/Splitter.h>
#include <Widget/Columns.h>
#include <x++/X.h>
#include <unistd.h>
#include <stdlib.h>
#include <font/font.h>
#include <graph/graph_png.h>
#include <ewoksys/sys.h>
#include <ewoksys/session.h>
#include <ewoksys/syscall.h>
#include <procinfo.h>

#include <string>
#include <vector>
using namespace std;

using namespace Ewok;

static const char* _states[] = {
	"unu",
	"crt",
	"slp",
	"wat",
	"blk",
	"rdy",
	"run",
	"zmb"
};

static const char* get_state(procinfo_t* proc) {
	static char ret[20];
	const uint32_t state_num = sizeof(_states) / sizeof(_states[0]);
	const char* state = "unk";

	if(proc == NULL)
		return state;

	if(proc->state >= 0 && (uint32_t)proc->state < state_num)
		state = _states[proc->state];

	if(proc->state == 4) {
		strcpy(ret, "blk");
	}
	else if(proc->state == 3) {
		snprintf(ret, sizeof(ret), "wat[%d]", proc->wait_for);
	}
	else  {
		snprintf(ret, sizeof(ret), "%s", state);
		if((proc->state == 5 || proc->state == 6) && proc->priority > 0)
			snprintf(ret, sizeof(ret), "%s(%d)", state, proc->priority);
	}
	return ret;
}

static const char* get_owner(procinfo_t* proc) {
	if(proc->uid < 0)
		return "kernel";

	session_info_t info;
	static char name[SESSION_USER_MAX+1] = {0};

	if(session_get_by_uid(proc->uid, &info) == 0)
		strncpy(name, info.user, SESSION_USER_MAX);
	else
		snprintf(name, sizeof(name), "%d", proc->uid);
	name[SESSION_USER_MAX] = 0;

	return name;
}

static procinfo_t* ps(int &num) {
	num = syscall0(SYS_GET_PROCS_NUM);
	procinfo_t* procs = (procinfo_t*)malloc(sizeof(procinfo_t)*num);
	int got = -1;
	if(num > 0 && procs != NULL)
		got = syscall2(SYS_GET_PROCS, (ewokos_addr_t)num, (ewokos_addr_t)(uint64_t)procs);
	if(got >= 0) {
		num = got;
		return procs;
	}
	else {
		num = 0;
		return NULL;
	}
}

typedef struct {
	sys_info_t sysInfo;
	procinfo_t* procs;
	int procNum;
	uint32_t sampleStep;
	bool valid;
} xprocs_sample_t;

static xprocs_sample_t _sample = {};

static inline int32_t to_percent(uint32_t usec) {
	int32_t perc = (int32_t)(usec/10000);
	if(perc < 0)
		return 0;
	if(perc > 100)
		return 100;
	return perc;
}

static inline uint32_t core_total_busy(const sys_info_t& info, uint32_t core) {
	if(core >= MAX_CORE_NUM)
		return 0;
	uint64_t total = (uint64_t)info.core_procs[core] + (uint64_t)info.core_kernels[core];
	if(total > 1000000ULL)
		total = 1000000ULL;
	return (uint32_t)total;
}

static void refresh_sample(uint32_t timerStep) {
	if(_sample.valid && _sample.sampleStep == timerStep)
		return;

	if(_sample.procs != NULL) {
		free(_sample.procs);
		_sample.procs = NULL;
	}

	memset(&_sample.sysInfo, 0, sizeof(sys_info_t));
	sys_get_sys_info(&_sample.sysInfo);
	if(_sample.sysInfo.cores > MAX_CORE_NUM)
		_sample.sysInfo.cores = MAX_CORE_NUM;
	_sample.procs = ps(_sample.procNum);
	_sample.sampleStep = timerStep;
	_sample.valid = true;
}

class Procs: public Columns {
	int coreIndex;
	bool fullInfo;
	procinfo_t* procs;
	int* threadNums;
	uint32_t* runUsecs; /*sum of proc and all its threads' run_usec*/
	int procNum;
protected:
	/*translate visible column to full-mode column index*/
	int logicalCol(int col) {
		if(fullInfo)
			return col;
		static const int mini[3] = {1, 2, 5}; /*PID, CPU, CMD*/
		return (col >= 0 && col < 3) ? mini[col] : -1;
	}

	void drawItem(graph_t* g, XTheme* theme, int row, int col, const grect_t& r) {
		font_t* font = theme->getFont();
		if(font == NULL || procs == NULL || row >= procNum)
			return;

		procinfo_t* proc = &procs[row];
		if(proc == NULL)
			return;

		col = logicalCol(col);

		char s[32] = { 0 };
		string str = "";

		if(col == 0) {
			str = get_owner(proc);
		}
		else if(col == 1) {
			snprintf(s, 15, "%d", proc->pid);
			str = s;
		}
		else if(col == 2) {
			uint32_t run_usec = proc->run_usec;
			if(runUsecs != NULL)
				run_usec = runUsecs[row];
			snprintf(s, sizeof(s), "%d:%d%%", proc->core, (int)(run_usec/10000));
			str = s;
		}
		else if(col == 3) {
			str = get_state(proc);
		}
		else if(col == 4) {
			get_mem_size_desc(proc->heap_size, s);
			str = s;
		}
		else if(col == 5) {
			//char s[128] = { 0 };
			//str = vfs_file_name(proc->cmd, s, 127);
			str = proc->cmd;
			if(!fullInfo) { /*short name only, no args and dir*/
				char cmd[sizeof(proc->cmd)] = { 0 };
				strncpy(cmd, proc->cmd, sizeof(cmd)-1);
				char* p = strchr(cmd, ' ');
				if(p != NULL)
					*p = 0;
				p = strrchr(cmd, '/');
				str = (p != NULL) ? (p+1) : cmd;
			}
			if(threadNums != NULL && threadNums[row] > 0)
				snprintf(s, sizeof(s), " [%dt]", threadNums[row]);
			else
				s[0] = 0;
			str += s;
		}
		int load = (int)(proc->run_usec/10000);
		if(runUsecs != NULL)
			load = (int)(runUsecs[row]/10000);
		if(load >= 80)
			graph_fill_rect(g, r.x, r.y, r.w, r.h, 0xffff6666);
		else if(load >= 60)
			graph_fill_rect(g, r.x, r.y, r.w, r.h, 0xffffaaaa);
		else if(load >= 40)
			graph_fill_rect(g, r.x, r.y, r.w, r.h, 0xffaaffaa);
		else if(load >= 20)
			graph_fill_rect(g, r.x, r.y, r.w, r.h, 0xffaaaaff);
		else if(load >= 5)
			graph_fill_rect(g, r.x, r.y, r.w, r.h, 0xffaaaaaa);

		graph_draw_text_font(g, r.x, r.y, str.c_str(),
			font, theme->basic.fontSize, theme->basic.docFGColor);
	}

	void build() {
		colNum = 0;
		if(fullInfo) {
			add("OWNER", X::hidpiSize(64));
			add("PID", X::hidpiSize(48));
			add("CPU", X::hidpiSize(56));
			add("STATE", X::hidpiSize(72));
			add("HEAP", X::hidpiSize(64));
		}
		else {
			add("PID", X::hidpiSize(48));
			add("CPU", X::hidpiSize(56));
		}
		add("CMD", 0);
	}

	void filter() {
		if(procs == NULL || procNum == 0 || coreIndex < 0)
			return;

		procinfo_t* procsNew = (procinfo_t*)malloc(sizeof(procinfo_t)*procNum);
		int* threadNumsNew = (int*)malloc(sizeof(int)*procNum);
		uint32_t* runUsecsNew = (uint32_t*)malloc(sizeof(uint32_t)*procNum);
		int num = 0;
		for(int i=0; i<procNum; i++) {
			procinfo_t* proc = &procs[i];
			if((int32_t)proc->core != coreIndex)
				continue;
			memcpy(&procsNew[num], &procs[i], sizeof(procinfo_t));
			threadNumsNew[num] = threadNums != NULL ? threadNums[i] : 0;
			runUsecsNew[num] = runUsecs != NULL ? runUsecs[i] : proc->run_usec;
			num++;
		}

		free(procs);
		procs = procsNew;
		free(threadNums);
		threadNums = threadNumsNew;
		free(runUsecs);
		runUsecs = runUsecsNew;
		procNum = num;
	}

public: 
	Procs() {
		procs = NULL;
		threadNums = NULL;
		runUsecs = NULL;
		coreIndex = -1;
		procNum = 0;
		fullInfo = true;
		build();
	}

	void setFullInfo(bool full) {
		if(fullInfo == full)
			return;
		fullInfo = full;
		build();
		update();
	}

	void setCore(uint32_t index) {
		if(index == 0)
			coreIndex = -1;
		else
			coreIndex = index - 1;
		off_y = 0;
		filter();
		update();
	}

	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		if((timerSteps % timerFPS) != 0)
			return;

		refresh_sample(timerSteps);
		if(procs != NULL) {
			free(procs);
			procs = NULL;
		}
		if(threadNums != NULL) {
			free(threadNums);
			threadNums = NULL;
		}
		if(runUsecs != NULL) {
			free(runUsecs);
			runUsecs = NULL;
		}
		procNum = 0;
		int num = _sample.procNum;
		if(num > 0 && _sample.procs != NULL) {
			procs = (procinfo_t*)malloc(sizeof(procinfo_t)*num);
			threadNums = (int*)calloc(num, sizeof(int));
			runUsecs = (uint32_t*)calloc(num, sizeof(uint32_t));
			if(procs != NULL && threadNums != NULL && runUsecs != NULL) {
				/*only list procs, count threads and sum their run_usec into owner proc*/
				for(int i=0; i<num; i++) {
					procinfo_t* p = &_sample.procs[i];
					if(p->type != TASK_TYPE_THREAD)
						continue;
					for(int j=0; j<num; j++) {
						procinfo_t* o = &_sample.procs[j];
						if(o->type != TASK_TYPE_THREAD && o->pid == p->father_pid) {
							threadNums[j]++;
							runUsecs[j] += p->run_usec;
							break;
						}
					}
				}
				int cnt = 0;
				for(int i=0; i<num; i++) {
					procinfo_t* p = &_sample.procs[i];
					if(p->type == TASK_TYPE_THREAD)
						continue;
					memcpy(&procs[cnt], p, sizeof(procinfo_t));
					threadNums[cnt] = threadNums[i];
					runUsecs[cnt] = runUsecs[i] + p->run_usec;
					cnt++;
				}
				procNum = cnt;
			}
			else {
				if(procs != NULL) {
					free(procs);
					procs = NULL;
				}
				if(threadNums != NULL) {
					free(threadNums);
					threadNums = NULL;
				}
				if(runUsecs != NULL) {
					free(runUsecs);
					runUsecs = NULL;
				}
			}
		}
		rowNum = procNum;
		filter();
		update();
	}
};

/* Per-core color, generated instead of cycled from a small fixed table:
   golden-angle hue spacing spreads any core count (64 and beyond) evenly
   around the color wheel without repeats, fixed saturation keeps the set
   harmonious, and alternating brightness keeps neighboring cores distinct
   even when their hues land close. Keep in sync with xcores' coreColor(). */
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

class Cores : public Widget {
	static const uint32_t HEART_BIT_NUM = 24;
	uint32_t index;
	bool loop;
	sys_info_t sysInfo;
	uint32_t coreBusy[MAX_CORE_NUM][HEART_BIT_NUM];

	int x_off;
	int y_off;
public:
	inline Cores() {
		index = 0;
		loop = false;
		x_off = 4;
		y_off = 4;
		memset(coreBusy, 0, sizeof(coreBusy));
		memset(&sysInfo, 0, sizeof(sys_info_t));
	}
	
	inline ~Cores() {
	}

	void updateCores(uint32_t timerSteps) {
		refresh_sample(timerSteps);
		sysInfo = _sample.sysInfo;

		for(uint32_t i=0; i<sysInfo.cores; i++) {
			coreBusy[i][index] = core_total_busy(sysInfo, i);
		}

		index++;
		if(index >= HEART_BIT_NUM) {
			loop = true;
			index = 0;
		}
		update();
	}

	static inline uint32_t getColor(int32_t core) {
		if(core < 0)
			core = 0;
		return coreColor((uint32_t)core);
	}

protected:
	void drawTitle(graph_t* g, XTheme* theme, uint32_t i, uint32_t color, const grect_t& r) {
		int x = r.x + x_off + i*60;
		graph_fill_rect(g, x, r.y+4, 10, 10, color);
		char s[24] = {0};

		int32_t perc = to_percent(core_total_busy(sysInfo, i));

		snprintf(s, 15, "%d:%d%%", i, perc);
		graph_draw_text_font(g, x+12, r.y+4, s, theme->getFont(), theme->basic.fontSize, color);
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

			int32_t perc = to_percent(coreBusy[i][k]);

			int x = (j+1) * xstep;
			int y = r.h - y_off - yzoom*(perc); //percentage
			if(last_y < 0)
				last_y = y;

			graph_wline(g, r.x+x_off+last_x, r.y+last_y, r.x+x_off+x, r.y+y, 2, color);
			last_x = x;
			last_y = y;
		}
	}

	void drawBG(graph_t* g, float xstep, float yzoom, const grect_t& r) {
		uint32_t color = 0xffbbbbbb;
		uint32_t bgColor = 0xff888888;
		uint32_t w = xstep*HEART_BIT_NUM;
		uint32_t h = yzoom*100;

		graph_fill_rect(g, r.x + x_off, r.y+ r.h - h - y_off,
				w, h, bgColor);

		for(uint32_t i=0; i<=HEART_BIT_NUM; i++) {
			graph_line(g, r.x + x_off + i*xstep, r.y + r.h - y_off,
					r.x + x_off + i*xstep, r.y + r.h - y_off - h, color);
		}

		for(uint32_t i=0; i<=10; i++) {
			graph_line(g, r.x + x_off, r.y + r.h - y_off - i*10*yzoom,
				r.x + w + x_off, r.y + r.h - y_off - i*10*yzoom, color);
		}

	}

	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_3d(g, r.x, r.y, r.w, r.h, theme->basic.bgColor, true);

		float xstep = (r.w - x_off*2)/ (float)HEART_BIT_NUM;
		float yzoom = (r.h - y_off*2)/ 100.0;
		if(yzoom == 0)
			yzoom = 1.0;

		drawBG(g, xstep, yzoom, r);
		if(sysInfo.cores == 0)
			return;

		for(uint32_t i=0; i<sysInfo.cores; i++) {
			uint32_t color = getColor(i);
			drawChat(g, i, xstep, yzoom, color, r);
		}
	}

	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		if((timerSteps % timerFPS) != 0)
			return;
		updateCores(timerSteps);
	}
};

class CoreList: public List {
	Procs* procs;
	uint32_t coreNum;
	sys_info_t sysInfo;

protected:
	void drawBG(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_3d(g, r.x, r.y, r.w, r.h, theme->basic.bgColor, false);
	}

	void drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r) {
		if(index < 0 || (uint32_t)index > coreNum)
			return;

		uint32_t color = theme->basic.fgColor;
		if(index == itemSelected) {
			graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.selectBGColor);
			//color = theme->basic.selectColor;
		}

		char s[64] = {0};
		if(index == 0)
			snprintf(s, sizeof(s), "all");
		else {
			color = Cores::getColor(index-1);
			int32_t proc = to_percent(sysInfo.core_procs[index-1]);
			int32_t kernel = to_percent(sysInfo.core_kernels[index-1]);
			snprintf(s, sizeof(s)-1, "%02d U:%02d%%,K:%02d%%", index-1, proc, kernel);
		}
		graph_draw_text_font(g, r.x+2, r.y+2, s, theme->getFont(), theme->basic.fontSize, color);
	}

	void onSelect(int index) {
		if(procs == NULL)
			return;
		procs->setCore(index);
	}

	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		if((timerSteps % timerFPS) != 0)
			return;

		loadCores(timerSteps);
		update();
	}
public:
	CoreList() {
		procs = NULL;
		loadCores(0);
	}

	void loadCores(uint32_t timerSteps) {
		refresh_sample(timerSteps);
		sysInfo = _sample.sysInfo;
		coreNum = sysInfo.cores;
		setItemNum(coreNum+1);
	}

	void setprocs(Procs* procs) {
		this->procs = procs;
	}
};

class MemInfo: public Widget {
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

protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.bgColor);

		sys_info_t sys_info;
		sys_state_t sys_state;
		sys_get_sys_info(&sys_info);
		syscall1(SYS_GET_SYS_STATE, (ewokos_addr_t)(uint64_t)&sys_state);
		char txt[32] = { 0 };

		/* Managed RAM: kernel core + heap pages the allocator actually owns;
		   firmware-reserved holes inside the usable span can never be
		   allocated and must not count as used. */
		uint64_t heap_span = sys_info.allocable_phy_mem_top - sys_info.allocable_phy_mem_base;
		uint64_t heap_ram = sys_state.allocable_ram;
		if(heap_ram == 0 || heap_ram > heap_span)
			heap_ram = heap_span;
		uint64_t kernel_span = sys_info.allocable_phy_mem_base - sys_info.phy_offset;
		uint64_t core = sys_state.kernel_ram ? sys_state.kernel_ram : kernel_span;
		uint64_t total = core + heap_ram;
		/* Exact free capacity: whole-page list + split-page 1K chunks +
		   kmalloc free blocks (kmalloc pages come from the same RAM). */
		uint64_t free = (uint64_t)sys_state.mem.free + sys_state.free_1k + sys_state.mem.kfree;
		if(free > total)
			free = total;
		char used_mem_str[32] = {0};
		memSizeStr(total - free, used_mem_str, 31);
		char t_mem_str[32] = {0};
		memSizeStr(total, t_mem_str, 31);
		snprintf(txt, 31, "%s/%s", used_mem_str, t_mem_str);

		/* vertically center by the scaled font height so the text stays
		   inside the hidpi-scaled widget at any scale (incl. fractional) */
		int fontSize = X::hidpiSize(12);
		graph_draw_text_font(g, r.x, r.y + (r.h - fontSize)/2,
				txt, theme->getFont(), fontSize, 0xFF000000);
	}

	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		if((timerSteps % timerFPS) != 0)
			return;
		update();
	}
};

int main(int argc, char** argv) {
	X x;
	WidgetWin win;
	RootWidget* root = new RootWidget();
	win.setRoot(root);
	root->setType(Container::HORIZONTAL);
	root->setAlpha(false);

	Container* c = new Container();
	c->setType(Container::VERTICAL);
	c->fix(X::hidpiSize(120), 0);
	root->add(c);

	CoreList* list = new CoreList();
	list->loadCores(0);
	list->setItemSize(X::hidpiSize(20));
	list->fix(0, list->getItemNum()*X::hidpiSize(20));
	c->add(list);

	Blank* gap = new Blank();
	gap->fix(0, X::hidpiSize(8));
	c->add(gap);

	Container* swRow = new Container();
	swRow->setType(Container::HORIZONTAL);
	swRow->fix(0, X::hidpiSize(24));
	c->add(swRow);

	Label* swLabel = new Label("full ");
	swRow->add(swLabel);

	SwitchButton* fullinfoSwitch = new SwitchButton();
	fullinfoSwitch->setName("fullinfoSwitch");
	fullinfoSwitch->fix(X::hidpiSize(40), 0);
	fullinfoSwitch->setOn(true);
	swRow->add(fullinfoSwitch);
	swRow->add(new Blank());

	c->add(new Blank());

	MemInfo* memInfo = new MemInfo();
	memInfo->fix(0, X::hidpiSize(20));
	c->add(memInfo);

	Cores* cores = new Cores();
	cores->fix(0, X::hidpiSize(72));
	c->add(cores);

	Splitter *splitter = new Splitter();
	splitter->attach(c);
	root->add(splitter);

	Procs* procs = new Procs();
	root->add(procs);
	list->setprocs(procs);
	fullinfoSwitch->setSwitchFunc([](SwitchButton* wd, bool on, void* arg) {
		(void)wd;
		((Procs*)arg)->setFullInfo(on);
	}, procs);

	Scroller* scrollerV = new Scroller();
	scrollerV->fix(X::hidpiSize(8), 0);
	root->add(scrollerV);
	procs->setScrollerV(scrollerV);

	win.open(&x, -1, -1, -1, 0, 0, "xprocs", XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT);
	win.setTimer(2);

	widgetXRun(&x, &win);
	return 0;
}
