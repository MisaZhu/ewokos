/* sysmonitor - dark sci-fi system dashboard for EwokOS (widget++).
   Every datum maps to a real kernel ABI field:
   - per-core U/K split  <- sys_info_t.core_procs[] / core_kernels[]
   - memory segments     <- sys_state_t.kernel_ram / sum(heap_size) /
                            mem.shared / dma_used / (mem.free+free_1k+mem.kfree)
   - managed/firmware    <- allocable_ram + kernel_ram vs total_usable_mem_size
   - uptime              <- kernel_usec ; elapsed <- kernel_usec - start_sec
   - task capacity       <- task count / max_task_num
   - syscall rate        <- delta svc_total
   - proc CPU%           <- sum(run_usec of proc + its threads) / 10000
   - state               <- procinfo_t.state + priority + wait_for (wat[pid])
   No swap/zram, no page cache, no per-core freq/temp, no loadavg: EwokOS
   does not expose them. */
#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/Button.h>
#include <Widget/Scroller.h>
#include <Widget/Scrollable.h>
#include <x++/X.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <font/font.h>
#include <graph/graph.h>
#include <ewoksys/sys.h>
#include <ewoksys/session.h>
#include <ewoksys/syscall.h>
#include <ewoksys/vdevice.h>
#include <tinyjson/tinyjson.h>
#include <procinfo.h>

#include <string>
using namespace std;
using namespace Ewok;

#define S(n) X::hidpiSize(n)

/* ---- sci-fi HUD palette (glass: fills carry alpha so the WM frost
   shows through, like the calendar app; ink/data colors stay opaque) ---- */
static const uint32_t FIELD   = 0x88070c16; /* window scrim (~53%), also theme bgColor */
static const uint32_t CARD    = 0x660d1526;
static const uint32_t CARD2   = 0x660e1728;
static const uint32_t PTOP    = 0x66101a2c;
static const uint32_t PBOT    = 0x660a111e;
static const uint32_t TILEBG  = 0x550b1322;
static const uint32_t TRACK   = 0x8816233a;
static const uint32_t FREESEG = 0xff22344e;
static const uint32_t INK     = 0xffeaf6ff;
static const uint32_t INK2    = 0xffa9bdd4;
static const uint32_t INK3    = 0xff7590ab;
static const uint32_t ROWINK  = 0xffc6d4e6;
static const uint32_t CYAN    = 0xff00e5ff;
static const uint32_t INDIGO  = 0xff8b7bff;
static const uint32_t MAGENTA = 0xffff2e88;
static const uint32_t LCYAN   = 0xff4dd8ff;
static const uint32_t GREEN   = 0xff3dff8c;
static const uint32_t ORANGE  = 0xffffb020;
static const uint32_t RED     = 0xffff2e5f;

static inline uint32_t LINE()  { return argb(43, 0, 229, 255); }
static inline uint32_t LINE2() { return argb(20, 0, 229, 255); }
/* logical 1px stroke weight: hairlines/borders scale with the hidpi ratio
   like every other metric (per-pixel data columns stay native) */
static inline int LW() { int w = S(1); return w > 0 ? w : 1; }

static inline uint32_t mixc(uint32_t a, uint32_t b, int p) { /* p: 0..256 of b */
	if(p < 0) p = 0;
	if(p > 256) p = 256;
	uint32_t aa = (a>>24)&0xff, ba = (b>>24)&0xff;
	uint32_t ar = (a>>16)&0xff, ag = (a>>8)&0xff, ab = a&0xff;
	uint32_t br = (b>>16)&0xff, bg = (b>>8)&0xff, bb = b&0xff;
	return ((aa + (ba-aa)*p/256) << 24) |
		((ar + (br-ar)*p/256) << 16) |
		((ag + (bg-ag)*p/256) << 8) |
		(ab + (bb-ab)*p/256);
}

static inline uint32_t loadColor(float l) {
	return l >= 75 ? RED : l >= 40 ? ORANGE : GREEN;
}
static inline uint32_t sparkColor(float l) {
	return l >= 75 ? MAGENTA : l >= 40 ? ORANGE : GREEN;
}

/* ---- text helpers ---- */
/* CJK labels need the system-cn face; the default theme font has no CJK
 * glyphs and silently drops them. Pick per-string so ASCII keeps the
 * crisp theme face while any non-ASCII run uses the CJK face. */
static font_t* g_cn = NULL;
static inline bool hasHi(const char* s) {
	for(; *s != 0; s++)
		if((unsigned char)*s >= 0x80)
			return true;
	return false;
}
static inline font_t* pickF(font_t* f, const char* s) {
	return (g_cn != NULL && hasHi(s)) ? g_cn : f;
}
/* Design body text runs ~20% below the system default (12 logical px).
   Bump every font size uniformly here so drawing (txt) and measurement
   (txtW/txtH) stay in agreement; the size arrives already HiDPI-scaled via
   S(n), so this preserves the device-pixel ratio. Layout spacing uses raw
   S() and is grown separately where it reserves text height. */
static inline int fz(int size) { return size + size/5; }
static inline void txt(graph_t* g, font_t* f, int x, int y,
		const char* s, int size, uint32_t color) {
	graph_draw_text_font(g, x, y, s, pickF(f, s), fz(size), color);
}
static inline int txtW(font_t* f, const char* s, int size) {
	uint32_t w = 0, h = 0;
	font_text_size(s, pickF(f, s), fz(size), &w, &h);
	return (int)w;
}
static inline int txtH(font_t* f, int size) {
	return font_get_height(f, fz(size));
}

/* CRT scanlines, phase-locked to absolute y so panels stay continuous */
static void scanlines(graph_t* g, const grect_t& r) {
	int p = S(3), t = LW();
	int y0 = r.y + ((p - (r.y % p)) % p);
	for(int y=y0; y<r.y+r.h; y+=p)
		graph_fill_rect(g, r.x, y, r.w, t, argb(7, 255, 255, 255));
}

/* panel chrome: vertical gradient, hairline border, HUD corner brackets */
static void panelBG(graph_t* g, const grect_t& r) {
	int den = r.h > 1 ? r.h-1 : 1;
	for(int y=0; y<r.h; y++)
		graph_fill_rect(g, r.x, r.y+y, r.w, 1, mixc(PTOP, PBOT, y*256/den));
	graph_round(g, r.x, r.y, r.w, r.h, S(8), LW(), LINE());
	uint32_t bc = argb(128, 0, 229, 255);
	int L = S(10);
	graph_fill_rect(g, r.x, r.y, L, LW(), bc);
	graph_fill_rect(g, r.x, r.y, LW(), L, bc);
	graph_fill_rect(g, r.x+r.w-L, r.y, L, LW(), bc);
	graph_fill_rect(g, r.x+r.w-LW(), r.y, LW(), L, bc);
	graph_fill_rect(g, r.x, r.y+r.h-LW(), L, LW(), bc);
	graph_fill_rect(g, r.x, r.y+r.h-L, LW(), L, bc);
	graph_fill_rect(g, r.x+r.w-L, r.y+r.h-LW(), L, LW(), bc);
	graph_fill_rect(g, r.x+r.w-LW(), r.y+r.h-L, LW(), L, bc);
}

/* small line-icon badge in the panel headers */
static void drawBadge(graph_t* g, int x, int y, int kind, uint32_t color) {
	int d = S(16);
	graph_fill_round(g, x, y, d, d, S(4), argb(34,
				(color>>16)&0xff, (color>>8)&0xff, color&0xff));
	int cx = x + d/2, cy = y + d/2;
	if(kind == 0) { /* cores: chip */
		graph_round(g, cx-S(4), cy-S(4), S(8), S(8), S(1), LW(), color);
		graph_fill_rect(g, cx-S(1), cy-S(1), S(2), S(2), color);
		graph_fill_rect(g, cx-S(2), y+S(1), LW(), S(2), color);
		graph_fill_rect(g, cx+S(2), y+S(1), LW(), S(2), color);
		graph_fill_rect(g, cx-S(2), y+d-S(3), LW(), S(2), color);
		graph_fill_rect(g, cx+S(2), y+d-S(3), LW(), S(2), color);
	}
	else if(kind == 1) { /* memory: dimm */
		graph_round(g, cx-S(5), cy-S(3), S(10), S(6), S(1), LW(), color);
		graph_fill_rect(g, cx-S(2), cy-S(3), LW(), S(6), color);
		graph_fill_rect(g, cx+S(1), cy-S(3), LW(), S(6), color);
	}
	else if(kind == 2) { /* history: trend */
		graph_wline(g, x+S(3), y+d-S(4), cx-S(1), cy, LW(), color);
		graph_wline(g, cx-S(1), cy, cx+S(2), cy+S(2), LW(), color);
		graph_wline(g, cx+S(2), cy+S(2), x+d-S(3), y+S(3), LW(), color);
	}
	else { /* processes: list */
		graph_fill_rect(g, x+S(3), cy-S(3), S(8), LW(), color);
		graph_fill_rect(g, x+S(3), cy, S(8), LW(), color);
		graph_fill_rect(g, x+S(3), cy+S(3), S(5), LW(), color);
		graph_fill_circle(g, x+d-S(4), cy+S(3), S(1), color);
	}
}

/* ---- formatting ---- */
static const char* fmtSize(uint64_t b, char* out, int len) {
	if(b >= 1024ULL*1024*1024)
		snprintf(out, len, "%u.%uG", (uint32_t)(b>>30),
				(uint32_t)(((b & 0x3fffffffULL)*10)>>30));
	else if(b >= 1024*1024)
		snprintf(out, len, "%uM", (uint32_t)(b>>20));
	else
		snprintf(out, len, "%uK", (uint32_t)(b>>10));
	return out;
}

static const char* fmtAge(uint32_t s, char* out, int len) {
	if(s >= 3600)
		snprintf(out, len, "%uh%um", s/3600, (s%3600)/60);
	else if(s >= 60)
		snprintf(out, len, "%um%us", s/60, s%60);
	else
		snprintf(out, len, "%us", s);
	return out;
}

/* ---- kernel sampling (1 Hz, cached per timer step like xprocs) ---- */
#define HIST_N  60
#define SPARK_N 18

typedef struct {
	int32_t  pid, uid, state, wait_for;
	uint32_t core, priority, age;
	float    cpu;
	uint64_t heap, shm;
	int      threads;
	char     name[48];
	char     cmd[PROC_INFO_MAX_CMD_LEN+1]; /* full path + arguments */
	char     owner[SESSION_USER_MAX+1];
} row_t;

typedef struct {
	sys_info_t  info;
	sys_state_t st;
	uint32_t cores;
	float    busy[MAX_CORE_NUM], cu[MAX_CORE_NUM], ck[MAX_CORE_NUM];
	float    spark[MAX_CORE_NUM][SPARK_N];
	uint32_t sparkIdx;
	bool     sparkLoop;
	float    cpuHist[HIST_N], memHist[HIST_N];
	uint32_t histNum;
	uint64_t managed, kmem, heapSum, shmSum, dma, freeMem, used, firmware;
	float    avgCpu, memPct;
	uint32_t uptime, taskNum, maxTask, pageSize;
	uint32_t svcRate, svcTotal, lastSvc;
	char     ip[16]; /* netd unicast, empty until a real address exists */
	row_t*   rows;
	int      rowNum;
	uint32_t step;
	bool     valid;
} sample_t;

static sample_t S_ = {};

/* sort: 0 cpu, 1 mem, 2 start time; dir -1 descending, 1 ascending */
static int sortKey = 0;
static int sortDir = -1;

static int rowCmp(const void* va, const void* vb) {
	const row_t* a = (const row_t*)va;
	const row_t* b = (const row_t*)vb;
	int d = 0;
	if(sortKey == 0)
		d = a->cpu > b->cpu ? 1 : (a->cpu < b->cpu ? -1 : 0);
	else if(sortKey == 1) {
		uint64_t ma = a->heap + a->shm, mb = b->heap + b->shm;
		d = ma > mb ? 1 : (ma < mb ? -1 : 0);
	}
	else /* start time: age ascending = oldest process first */
		d = a->age > b->age ? 1 : (a->age < b->age ? -1 : 0);
	if(d == 0)
		return a->pid - b->pid;
	return d * sortDir;
}

static procinfo_t* ps(int& num) {
	num = syscall0(SYS_GET_PROCS_NUM);
	procinfo_t* procs = (procinfo_t*)malloc(sizeof(procinfo_t)*num);
	int got = -1;
	if(num > 0 && procs != NULL)
		got = syscall2(SYS_GET_PROCS, (ewokos_addr_t)num,
				(ewokos_addr_t)(uint64_t)procs);
	if(got >= 0) {
		num = got;
		return procs;
	}
	if(procs != NULL)
		free(procs);
	num = 0;
	return NULL;
}

static void refresh_sample(uint32_t step) {
	if(S_.valid && S_.step == step)
		return;
	bool first = !S_.valid;

	if(S_.rows != NULL) {
		free(S_.rows);
		S_.rows = NULL;
	}
	S_.rowNum = 0;

	memset(&S_.info, 0, sizeof(sys_info_t));
	sys_get_sys_info(&S_.info);
	syscall1(SYS_GET_SYS_STATE, (ewokos_addr_t)(uint64_t)&S_.st);
	S_.cores = S_.info.cores;
	if(S_.cores > MAX_CORE_NUM)
		S_.cores = MAX_CORE_NUM;
	S_.uptime = (uint32_t)(S_.st.kernel_usec / 1000000ULL);
	S_.maxTask = S_.info.max_task_num;
	S_.pageSize = S_.info.page_size;

	/* network: netd owns the DHCP/static address (the wlan driver never
	   knows its own ip). Show it only once a real unicast exists -
	   0.0.0.0 means the lease is still being negotiated. */
	S_.ip[0] = 0;
	char* nret = dev_cmd("/dev/net0", "ip");
	if(nret != NULL) {
		json_var_t* arr = json_parse_str(nret);
		free(nret);
		if(arr != NULL) {
			uint32_t n = json_var_array_size(arr);
			for(uint32_t i=0; i<n; i++) {
				json_var_t* it = json_var_array_get_var(arr, i);
				if(it == NULL)
					continue;
				const char* ip = json_get_str_def(it, "ip", "");
				if(ip[0] != 0 && strcmp(ip, "0.0.0.0") != 0) {
					snprintf(S_.ip, sizeof(S_.ip), "%s", ip);
					break;
				}
			}
			json_var_unref(arr);
		}
	}

	/* processes: list procs only, fold threads into their owner */
	int num = 0;
	procinfo_t* procs = ps(num);
	S_.taskNum = num;
	if(num > 0 && procs != NULL) {
		int* tnum = (int*)calloc(num, sizeof(int));
		uint32_t* tusec = (uint32_t*)calloc(num, sizeof(uint32_t));
		/* dominant core: the owner's CPU% folds in every thread, so the CORE
		   column must name the core that actually burns the most cycles (the
		   owner or whichever thread has the largest run_usec), not merely the
		   owner's own core - otherwise a process whose hot thread sits on
		   another core reads as "C2 100%" while the CORES grid lights up C6. */
		uint32_t* tcore = (uint32_t*)calloc(num, sizeof(uint32_t));
		uint32_t* tmax = (uint32_t*)calloc(num, sizeof(uint32_t));
		row_t* rows = (row_t*)calloc(num, sizeof(row_t));
		if(tnum != NULL && tusec != NULL && tcore != NULL &&
				tmax != NULL && rows != NULL) {
			for(int i=0; i<num; i++) {
				procinfo_t* p = &procs[i];
				if(p->type == TASK_TYPE_THREAD)
					continue;
				tcore[i] = p->core;
				tmax[i] = p->run_usec;
			}
			for(int i=0; i<num; i++) {
				procinfo_t* p = &procs[i];
				if(p->type != TASK_TYPE_THREAD)
					continue;
				for(int j=0; j<num; j++) {
					procinfo_t* o = &procs[j];
					if(o->type != TASK_TYPE_THREAD && o->pid == p->father_pid) {
						tnum[j]++;
						tusec[j] += p->run_usec;
						if(p->run_usec > tmax[j]) {
							tmax[j] = p->run_usec;
							tcore[j] = p->core;
						}
						break;
					}
				}
			}
			int cnt = 0;
			for(int i=0; i<num; i++) {
				procinfo_t* p = &procs[i];
				if(p->type == TASK_TYPE_THREAD)
					continue;
				row_t* r = &rows[cnt];
				r->pid = p->pid;
				r->uid = p->uid;
				r->state = p->state;
				r->wait_for = p->wait_for;
				r->core = tcore[i];
				r->priority = p->priority;
				r->age = S_.uptime > p->start_sec ? S_.uptime - p->start_sec : 0;
				uint64_t usec = (uint64_t)tusec[i] + p->run_usec;
				r->cpu = usec / 10000.0f;
				if(r->cpu > 999.0f)
					r->cpu = 999.0f;
				r->heap = p->heap_size;
				r->shm = p->shm_size;
				r->threads = tnum[i];
				/* full command line (path + args) for the wide NAME column */
				strncpy(r->cmd, p->cmd, PROC_INFO_MAX_CMD_LEN);
				r->cmd[PROC_INFO_MAX_CMD_LEN] = 0;
				/* short name: no args, no dir */
				char cmd[PROC_INFO_MAX_CMD_LEN+1];
				strncpy(cmd, p->cmd, PROC_INFO_MAX_CMD_LEN);
				cmd[PROC_INFO_MAX_CMD_LEN] = 0;
				char* sp = strchr(cmd, ' ');
				if(sp != NULL)
					*sp = 0;
				char* slash = strrchr(cmd, '/');
				snprintf(r->name, sizeof(r->name), "%.*s",
						(int)(sizeof(r->name)-1),
						slash != NULL ? slash+1 : cmd);
				if(p->uid < 0)
					strncpy(r->owner, "kernel", sizeof(r->owner)-1);
				else {
					session_info_t si;
					if(session_get_by_uid(p->uid, &si) == 0)
						strncpy(r->owner, si.user, SESSION_USER_MAX);
					else
						snprintf(r->owner, sizeof(r->owner), "%d", p->uid);
				}
				cnt++;
			}
			S_.rows = rows;
			S_.rowNum = cnt;
		}
		else {
			if(rows != NULL)
				free(rows);
		}
		if(tnum != NULL)
			free(tnum);
		if(tusec != NULL)
			free(tusec);
		if(tcore != NULL)
			free(tcore);
		if(tmax != NULL)
			free(tmax);
	}
	if(procs != NULL)
		free(procs);

	/* per-core load + sparkline history */
	float sum = 0;
	for(uint32_t i=0; i<S_.cores; i++) {
		uint64_t b = (uint64_t)S_.info.core_procs[i] + S_.info.core_kernels[i];
		if(b > 1000000ULL)
			b = 1000000ULL;
		S_.busy[i] = b / 10000.0f;
		S_.cu[i] = S_.info.core_procs[i] / 10000.0f;
		S_.ck[i] = S_.info.core_kernels[i] / 10000.0f;
		if(S_.cu[i] > 100) S_.cu[i] = 100;
		if(S_.ck[i] > 100) S_.ck[i] = 100;
		if(first) {
			for(int j=0; j<SPARK_N; j++)
				S_.spark[i][j] = S_.busy[i];
		}
		S_.spark[i][S_.sparkIdx] = S_.busy[i];
		sum += S_.busy[i];
	}
	if(S_.cores > 0) {
		S_.sparkIdx++;
		if(S_.sparkIdx >= SPARK_N) {
			S_.sparkIdx = 0;
			S_.sparkLoop = true;
		}
		S_.avgCpu = sum / S_.cores;
	}

	/* managed RAM: kernel core + heap pages the allocator actually owns;
	   firmware-reserved holes inside the usable span never count as used */
	uint64_t heap_span = S_.info.allocable_phy_mem_top -
		S_.info.allocable_phy_mem_base;
	uint64_t heap_ram = S_.st.allocable_ram;
	if(heap_ram == 0 || heap_ram > heap_span)
		heap_ram = heap_span;
	uint64_t kernel_span = S_.info.allocable_phy_mem_base - S_.info.phy_offset;
	uint64_t core = S_.st.kernel_ram ? S_.st.kernel_ram : kernel_span;
	S_.managed = core + heap_ram;
	uint64_t fr = (uint64_t)S_.st.mem.free + S_.st.free_1k + S_.st.mem.kfree;
	if(fr > S_.managed)
		fr = S_.managed;
	S_.freeMem = fr;
	S_.used = S_.managed - fr;
	S_.kmem = core;
	S_.dma = S_.st.dma_used;
	S_.shmSum = S_.st.mem.shared;
	S_.heapSum = 0;
	for(int i=0; i<S_.rowNum; i++)
		S_.heapSum += S_.rows[i].heap;
	S_.firmware = S_.info.total_usable_mem_size > S_.managed ?
		S_.info.total_usable_mem_size - S_.managed : 0;
	S_.memPct = S_.managed ? S_.used * 100.0f / S_.managed : 0;

	/* 60 s history, newest sample == the live snapshot */
	if(S_.histNum < HIST_N) {
		S_.cpuHist[S_.histNum] = S_.avgCpu;
		S_.memHist[S_.histNum] = S_.memPct;
		S_.histNum++;
	}
	else {
		memmove(S_.cpuHist, S_.cpuHist+1, (HIST_N-1)*sizeof(float));
		memmove(S_.memHist, S_.memHist+1, (HIST_N-1)*sizeof(float));
		S_.cpuHist[HIST_N-1] = S_.avgCpu;
		S_.memHist[HIST_N-1] = S_.memPct;
	}

	uint32_t svc = S_.st.svc_total;
	S_.svcRate = first ? 0 : svc - S_.lastSvc;
	S_.lastSvc = svc;
	S_.svcTotal = svc;

	if(S_.rows != NULL && S_.rowNum > 1)
		qsort(S_.rows, S_.rowNum, sizeof(row_t), rowCmp);

	S_.step = step;
	S_.valid = true;
}

static const char* stateText(const row_t* r, char* out, int len) {
	static const char* states[] = {"unu","crt","slp","wat","blk","rdy","run","zmb"};
	const char* s = "unk";
	if(r->state >= 0 && r->state < 8)
		s = states[r->state];
	if(r->state == 3)
		snprintf(out, len, "wat[%d]", r->wait_for);
	else if((r->state == 5 || r->state == 6) && r->priority > 0)
		snprintf(out, len, "%s(%u)", s, r->priority);
	else
		snprintf(out, len, "%s", s);
	return out;
}

static uint32_t stateColor(int state) {
	if(state == 3 || state == 4)
		return ORANGE;
	if(state == 5 || state == 6)
		return GREEN;
	if(state == 7)
		return RED;
	return INK3;
}

/* ---- core grid geometry: L <=8 big tiles in the left column; above that
   the grid grows in 16-core blocks (4x4 roomy tiles). Blocks spread
   horizontally first while the window is wide enough (the left column
   widens, the process list keeps the right side at full height), then
   stack vertically while height allows; only what still doesn't fit is
   paginated. Dashboard::onLayout picks the geometry and CoresPanel reads
   it back from g_coresLay. ---- */
static inline int coreTier(uint32_t cores) {
	return cores <= 8 ? 0 : 1;
}
typedef struct {
	int cols;   /* tile columns */
	int per;    /* cores per page */
	int panelH; /* header + grid + footer */
	int leftW;  /* chosen left-column width */
} cores_layout_t;
static cores_layout_t g_coresLay = {4, 16, 0, 0};

/* minimum process-panel width: every fixed table column + a readable
   NAME floor + panel chrome (pads + scroller). The cores column may only
   grow into space left over after this, so the process list never gets
   squeezed into clipped/overlapping columns. */
static int procMinW(bool wide) {
	int fixed = wide ?
		S(30)+S(44)+S(56)+S(76)+S(36)+S(46)+S(46)+S(32)+S(56) :
		S(26)+S(44)+S(74)+S(38)+S(44);
	return fixed + S(80) + S(20);
}

static cores_layout_t coresLayout(uint32_t cores, int baseW, int maxW, int bodyH) {
	cores_layout_t L;
	if(cores == 0)
		cores = 1;
	int gap = S(3);
	int tileH = coreTier(cores) == 0 ? S(70) : S(48);
	int overhead = S(4) + S(18) + S(4) + S(3) + S(13) + S(5);
	L.leftW = baseW;
	if(coreTier(cores) == 0) {
		L.cols = cores < 4 ? (int)cores : 4;
		L.per = (int)cores;
	}
	else {
		int blocks = ((int)cores + 15) / 16;
		/* horizontal blocks: keep tiles >= S(60) wide so the C%02u label
		   + percent never collide; maxW already reserves procMinW */
		int hMax = (maxW - S(12) + gap) / (4*(S(60) + gap));
		if(hMax < 1)
			hMax = 1;
		/* vertical blocks: leave the lower bands their S(232) minimum */
		int maxGridH = bodyH - S(232) - S(4)*2 - overhead;
		int vMax = (maxGridH + gap) / (tileH + gap) / 4;
		if(vMax < 1)
			vMax = 1;
		int h = blocks < hMax ? blocks : hMax;
		int v = (blocks + h - 1) / h;
		if(v > vMax)
			v = vMax;
		L.cols = 4*h;
		L.per = 16*h*v;
		if(L.per > (int)cores)
			L.per = (int)cores;
		if(h > 1) {
			/* roomy ~S(72) tiles for the extra blocks, capped by the
			   space the process column can spare */
			int want = S(12) + 4*h*S(72) + (4*h-1)*gap;
			L.leftW = want < maxW ? want : maxW;
			if(L.leftW < baseW)
				L.leftW = baseW;
		}
	}
	int shown = (int)cores < L.per ? (int)cores : L.per;
	int rows = (shown + L.cols - 1) / L.cols;
	L.panelH = overhead + rows*tileH + (rows-1)*gap;
	return L;
}

/* ---- top strip ---- */
class Strip: public Widget {
	bool wide;
	uint32_t lastSteps;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		font_t* f = theme->getFont();
		graph_fill_round(g, r.x, r.y, r.w, r.h, S(7), CARD);
		graph_round(g, r.x, r.y, r.w, r.h, S(7), LW(), LINE());
		int cy = r.y + r.h/2;
		int x = r.x + S(8);
		char v[64], a[32], b[32];
		struct { const char* label; const char* val; uint32_t dot; } items[5];
		snprintf(v, sizeof(v), "%d%%", (int)(S_.avgCpu + 0.5f));
		items[0] = {"CPU", v, CYAN};
		char mv[96];
		fmtSize(S_.used, a, sizeof(a));
		fmtSize(S_.managed, b, sizeof(b));
		snprintf(mv, sizeof(mv), "%s/%s %d%%", a, b, (int)(S_.memPct + 0.5f));
		items[1] = {"MEM", mv, INDIGO};
		char sv[32];
		fmtSize(S_.shmSum, sv, sizeof(sv));
		items[2] = {"SHM", sv, 0};
		char tv[48];
		snprintf(tv, sizeof(tv), "%u/%u", S_.taskNum, S_.maxTask);
		items[3] = {"TASK", tv, 0};
		char uv[32];
		fmtAge(S_.uptime, uv, sizeof(uv));
		items[4] = {"UP", uv, 0};
		for(int i=0; i<5; i++) {
			if(items[i].dot != 0) {
				graph_fill_circle(g, x+S(3), cy, S(3), items[i].dot);
				x += S(10);
			}
			txt(g, f, x, cy - txtH(f, S(9))/2, items[i].label, S(9), INK2);
			x += txtW(f, items[i].label, S(9)) + S(4);
			txt(g, f, x, cy - txtH(f, S(10))/2, items[i].val, S(10), INK);
			x += txtW(f, items[i].val, S(10)) + S(7);
			if(i < 4) {
				graph_fill_rect(g, x, r.y+S(4), LW(), r.h-S(8), LINE2());
				x += S(7);
			}
		}
		/* right: live pulse + host + ip. The pulse dot is a drawLive
		   overlay, not part of the cached base frame: it animates every
		   timer tick while the base only re-renders when data changes.
		   The ip only appears once netd reports a real unicast; host and
		   ip are dropped (host first) if they would reach the left items. */
		int rx = r.x + r.w - S(8);
		txt(g, f, rx - txtW(f, "1s", S(9)), cy - txtH(f, S(9))/2, "1s", S(9), GREEN);
		rx -= txtW(f, "1s", S(9)) + S(5) + S(8);
		char host[96], ips[24];
		int hostW = 0, ipW = 0;
		if(wide) {
			snprintf(host, sizeof(host), "%s · %s · %uC",
					S_.info.machine, S_.info.arch, S_.cores);
			hostW = txtW(f, host, S(9)) + S(8);
		}
		if(S_.ip[0] != 0) {
			snprintf(ips, sizeof(ips), "IP %s", S_.ip);
			ipW = txtW(f, ips, S(9)) + S(8);
		}
		if(rx - hostW - ipW < x + S(6))
			hostW = 0;
		if(rx - hostW - ipW < x + S(6))
			ipW = 0;
		if(hostW > 0) {
			rx -= hostW;
			txt(g, f, rx, cy - txtH(f, S(9))/2, host, S(9), INK3);
		}
		if(ipW > 0) {
			rx -= ipW;
			txt(g, f, rx, cy - txtH(f, S(9))/2, ips, S(9), GREEN);
		}
		scanlines(g, r);
	}
	void onTimer(uint32_t fps, uint32_t steps) {
		lastSteps = steps;
		if((steps % fps) == 0) {
			refresh_sample(steps);
			update();
		}
		else if(getWin() != NULL)
			getWin()->repaint(); /* pulse only: present the cached frame */
	}
public:
	Strip() {
		wide = false;
		lastSteps = 0;
		setAlpha(true);
	}
	/* live pulse dot, painted over the freshly blitted base frame */
	void drawLive(graph_t* g, font_t* f) {
		grect_t r = getRootArea();
		if(r.w <= 0 || r.h <= 0)
			return;
		static const uint32_t pulse[8] = {255,210,160,100,100,160,210,255};
		int cy = r.y + r.h/2;
		int rx = r.x + r.w - S(8) - txtW(f, "1s", S(9)) - S(5);
		graph_set_clip(g, r.x, r.y, r.w, r.h);
		graph_fill_circle(g, rx, cy, S(3), argb(pulse[lastSteps % 8], 61, 255, 140));
	}
	void setWide(bool w) {
		if(wide == w)
			return;
		wide = w;
		update();
	}
};

/* ---- cores panel with pager ---- */
class CoresPanel: public Widget {
	int page;
	grect_t hits[12];
	int hitPage[12];
	int hitNum;
protected:
	void drawTile(graph_t* g, font_t* f, uint32_t id, const grect_t& r, int tier) {
		float busy = S_.busy[id], u = S_.cu[id], k = S_.ck[id];
		/* one load hue drives the number, border and tint alike: green idle,
		   orange busy, magenta hot (matches the reference, not red) */
		uint32_t lc = sparkColor(busy);
		uint32_t lr = (lc>>16)&0xff, lg = (lc>>8)&0xff, lb = lc&0xff;
		int ba = busy >= 75 ? 150 : busy >= 40 ? 100 : 70;
		int ta = busy >= 75 ? 26 : busy >= 40 ? 18 : 10;
		graph_fill_round(g, r.x, r.y, r.w, r.h, S(5), TILEBG);
		graph_fill_round(g, r.x, r.y, r.w, r.h, S(5), argb(ta, lr, lg, lb));
		graph_round(g, r.x, r.y, r.w, r.h, S(5), LW(), argb(ba, lr, lg, lb));

		int px = tier == 0 ? S(6) : S(3);
		int py = tier == 0 ? S(3) : S(1);
		int cnSize = tier == 0 ? S(9) : S(8);
		int cpSize = tier == 0 ? S(16) : S(12);
		char s[24];
		snprintf(s, sizeof(s), "C%02u", id);
		txt(g, f, r.x+px, r.y+py, s, cnSize, INK3);
		/* big percent, right aligned */
		snprintf(s, sizeof(s), "%d", (int)(busy + 0.5f));
		int nw = txtW(f, s, cpSize);
		int pw = txtW(f, "%", cpSize*2/3);
		int nx = r.x + r.w - px - nw - pw;
		txt(g, f, nx, r.y+py, s, cpSize, lc);
		txt(g, f, nx+nw, r.y+py + (cpSize - cpSize*2/3), "%", cpSize*2/3, lc);
		int y = r.y + py + txtH(f, cpSize) + S(1);

		snprintf(s, sizeof(s), "U %d%%", (int)(u + 0.5f));
		txt(g, f, r.x+px, y, s, S(8), CYAN);
		snprintf(s, sizeof(s), "K %d%%", (int)(k + 0.5f));
		txt(g, f, r.x+r.w-px-txtW(f, s, S(8)), y, s, S(8), MAGENTA);
		y += txtH(f, S(8)) + S(1);

		int barH = tier == 0 ? S(5) : S(3);
		int barY = r.y + r.h - py - barH;
		int sparkH = barY - y - S(1);
		int sparkW = r.w - px*2;
		if(sparkH >= S(3) && sparkW > 4) {
			int n = S_.sparkLoop ? SPARK_N : (int)S_.sparkIdx;
			if(n >= 2) {
				uint32_t sc = sparkColor(busy);
				uint32_t fill = argb(40, (sc>>16)&0xff, (sc>>8)&0xff, sc&0xff);
				float vals[SPARK_N];
				for(int j=0; j<n; j++) {
					int idx = S_.sparkLoop ? (S_.sparkIdx + j) % SPARK_N : j;
					vals[j] = S_.spark[id][idx];
				}
				int lx = r.x + px, ly = barY - S(1);
				for(int j=0; j<n; j++) {
					int xx = r.x + px + j*(sparkW-1)/(n-1);
					int yy = barY - S(1) - (int)(vals[j]/100.0f*(sparkH-1));
					graph_fill_rect(g, xx, yy, 1, barY-S(1)-yy, fill);
					if(j > 0)
						graph_wline(g, lx, ly, xx, yy, LW(), sc);
					lx = xx;
					ly = yy;
				}
			}
		}
		/* U/K bar */
		graph_fill_round(g, r.x+px, barY, sparkW, barH, S(1), argb(20, 255, 255, 255));
		int uw = (int)(u/100.0f*sparkW);
		int kw = (int)(k/100.0f*sparkW);
		if(uw + kw > sparkW)
			kw = sparkW - uw;
		if(uw > 0)
			graph_fill_rect(g, r.x+px, barY, uw, barH, CYAN);
		if(kw > 0)
			graph_fill_rect(g, r.x+px+uw, barY, kw, barH, MAGENTA);
	}

	void drawPager(graph_t* g, font_t* f, const grect_t& r,
			uint32_t cores, int pages, int per) {
		hitNum = 0;
		int bh = S(15), bw = S(17), gap = S(3);
		char s[32];
		if(pages <= 1) {
			snprintf(s, sizeof(s), "%uC", cores);
			txt(g, f, r.x+r.w-txtW(f, s, S(8)), r.y+(r.h-txtH(f, S(8)))/2,
					s, S(8), INK3);
			return;
		}
		snprintf(s, sizeof(s), "%uC · %d/pg", cores, per);
		int labelW = txtW(f, s, S(8));
		int total = labelW + S(4) + (pages+2)*bw + (pages+1)*gap;
		int x = r.x + r.w - total;
		int y = r.y + (r.h - bh)/2;
		txt(g, f, x, r.y+(r.h-txtH(f, S(8)))/2, s, S(8), INK3);
		x += labelW + S(4);
		for(int i=0; i<pages+2; i++) {
			int target;
			const char* label;
			char num[8];
			bool disabled = false, active = false;
			if(i == 0) {
				target = page - 1;
				label = "<";
				disabled = page == 0;
			}
			else if(i == pages+1) {
				target = page + 1;
				label = ">";
				disabled = page == pages-1;
			}
			else {
				target = i-1;
				snprintf(num, sizeof(num), "%d", i > 99 ? 99 : i);
				label = num;
				active = target == page;
			}
			uint32_t bg = active ? CYAN : argb(15, 0, 229, 255);
			uint32_t bd = active ? CYAN : argb(56, 0, 229, 255);
			uint32_t fg = active ? 0xff06121f : (disabled ? INK3 : INK2);
			if(disabled)
				bg = argb(8, 0, 229, 255);
			graph_fill_round(g, x, y, bw, bh, S(5), bg);
			graph_round(g, x, y, bw, bh, S(5), LW(), bd);
			txt(g, f, x+(bw-txtW(f, label, S(9)))/2,
					y+(bh-txtH(f, S(9)))/2, label, S(9), fg);
			if(!disabled && hitNum < 12) {
				hits[hitNum] = {x, y, bw, bh};
				hitPage[hitNum] = target;
				hitNum++;
			}
			x += bw + gap;
		}
	}

	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		font_t* f = theme->getFont();
		panelBG(g, r);
		uint32_t cores = S_.cores;
		if(cores == 0)
			cores = 1;
		int tier = coreTier(cores);
		int cols = g_coresLay.cols;
		int per = g_coresLay.per;
		int pages = ((int)cores + per - 1) / per;
		if(page >= pages)
			page = pages - 1;
		if(page < 0)
			page = 0;

		int pad = S(6);
		int hy = r.y + S(4);
		drawBadge(g, r.x+pad, hy, 0, CYAN);
		txt(g, f, r.x+pad+S(19), hy+(S(16)-txtH(f, S(11)))/2, "CORES", S(11), INK);
		/* irq/lock overhead is excluded from the tiles' load (the kernel
		   subtracts it from the residual); show the average here so the
		   number stays visible without inflating any core's load. Placed
		   after the measured title so the two never collide; the pager
		   head starts after it (pager content is right-aligned). */
		int hx = r.x+pad+S(60);
		if(S_.cores > 0) {
			float irqAvg = 0;
			for(uint32_t i=0; i<S_.cores; i++)
				irqAvg += S_.st.core_irqs[i]/10000.0f;
			irqAvg /= S_.cores;
			char iq[24];
			snprintf(iq, sizeof(iq), "irq %d%%", (int)(irqAvg+0.5f));
			int tx = r.x+pad+S(19)+txtW(f, "CORES", S(11))+S(8);
			txt(g, f, tx, hy+(S(18)-txtH(f, S(8)))/2, iq, S(8), ORANGE);
			hx = tx + txtW(f, iq, S(8)) + S(8);
		}
		grect_t head = {hx, hy, r.x+r.w-pad-hx, S(18)};
		drawPager(g, f, head, cores, pages, per);

		int gy = hy + S(18) + S(4);
		int innerW = r.w - pad*2;
		int gap = S(3);
		int tileW = (innerW - (cols-1)*gap) / cols;
		int gx = r.x + pad;
		if(tileW > S(120)) {
			/* ultra-wide band: cap the tile and center the grid instead
			   of stretching one tile across half the window */
			tileW = S(120);
			gx += (innerW - (cols*tileW + (cols-1)*gap)) / 2;
		}
		int tileH = tier == 0 ? S(70) : S(48);
		int start = page * per;
		int end = start + per;
		if(end > (int)cores)
			end = cores;
		for(int i=start; i<end; i++) {
			int k = i - start;
			grect_t tr = {gx+(k%cols)*(tileW+gap),
				gy+(k/cols)*(tileH+gap), tileW, tileH};
			drawTile(g, f, i, tr, tier);
		}

		/* footer: avg / peak / hot + U/K legend */
		int fy = r.y + r.h - S(5) - S(13);
		float mx = 0;
		int mi = 0, hot = 0;
		for(uint32_t i=0; i<S_.cores; i++) {
			if(S_.busy[i] > mx) {
				mx = S_.busy[i];
				mi = i;
			}
			if(S_.busy[i] >= 75)
				hot++;
		}
		char s[96], s2[32];
		snprintf(s, sizeof(s), "avg %d%% · peak C%d %d%% · ",
				(int)(S_.avgCpu+0.5f), mi, (int)(mx+0.5f));
		snprintf(s2, sizeof(s2), "%d hot", hot);
		int fx = r.x + pad;
		int fcy = fy + (S(13)-txtH(f, S(8)))/2;
		txt(g, f, fx, fcy, s, S(8), INK3);
		fx += txtW(f, s, S(8));
		txt(g, f, fx, fcy, s2, S(8), RED);
		/* legend right: K is kernel-on-behalf time only; irq/lock overhead
		   is excluded from load and shown as "irq N%" in the header */
		int lx = r.x + r.w - pad;
		lx -= txtW(f, "kernel", S(8));
		txt(g, f, lx, fcy, "kernel", S(8), INK3);
		lx -= S(10);
		graph_fill_round(g, lx, fy+S(2), S(7), S(7), S(2), MAGENTA);
		lx -= S(6) + txtW(f, "user", S(8));
		txt(g, f, lx, fcy, "user", S(8), INK3);
		lx -= S(10);
		graph_fill_round(g, lx, fy+S(2), S(7), S(7), S(2), CYAN);
		scanlines(g, r);
	}

	bool onMouse(xevent_t* ev) {
		if(ev->state != MOUSE_STATE_CLICK)
			return false;
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		gpos_t org = getRootPos();
		for(int i=0; i<hitNum; i++) {
			/* hits stored in root coords, compare widget-local */
			grect_t lr = {hits[i].x - org.x, hits[i].y - org.y,
				hits[i].w, hits[i].h};
			if(check_in_rect(p.x, p.y, &lr)) {
				page = hitPage[i];
				update();
				return true;
			}
		}
		return false;
	}

	void onTimer(uint32_t fps, uint32_t steps) {
		if((steps % fps) != 0)
			return;
		refresh_sample(steps);
		update();
	}
public:
	CoresPanel() {
		page = 0;
		hitNum = 0;
		setAlpha(true);
	}
};/* ---- memory panel: donut + stacked bar + legend ---- */
struct MemSeg {
	const char* name;
	uint64_t bytes;
	uint32_t color;
};

static void memSegs(MemSeg out[5]) {
	out[0] = {"kernel", S_.kmem, CYAN};
	out[1] = {"heap", S_.heapSum, INDIGO};
	out[2] = {"shared", S_.shmSum, MAGENTA};
	out[3] = {"DMA", S_.dma, LCYAN};
	out[4] = {"free", S_.freeMem, FREESEG};
}

/* attribution can overlap (shm inside heap spans): scale the four occupied
   segments down so the bar/donut always sum to the honest used total */
static float memScale() {
	uint64_t ksum = S_.kmem + S_.heapSum + S_.shmSum + S_.dma;
	if(ksum > S_.used && ksum > 0)
		return (float)S_.used / (float)ksum;
	return 1.0f;
}

static inline float normAng(float a) {
	while(a < 0)
		a += 360;
	while(a >= 360)
		a -= 360;
	return a;
}

class MemPanel: public Widget {
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		font_t* f = theme->getFont();
		panelBG(g, r);
		int pad = S(6);
		int hy = r.y + S(4);
		drawBadge(g, r.x+pad, hy, 1, INDIGO);
		txt(g, f, r.x+pad+S(19), hy+(S(16)-txtH(f, S(11)))/2, "MEMORY", S(11), INK);

		char a[32], b[32], s[128];
		fmtSize(S_.used, a, sizeof(a));
		fmtSize(S_.managed, b, sizeof(b));
		snprintf(s, sizeof(s), "%s/%s · free", a, b);
		int sx = r.x + r.w - pad;
		char fr[32];
		fmtSize(S_.freeMem, fr, sizeof(fr));
		sx -= txtW(f, fr, S(9));
		txt(g, f, sx, hy+(S(16)-txtH(f, S(9)))/2, fr, S(9), GREEN);
		sx -= txtW(f, s, S(9)) + S(2);
		txt(g, f, sx, hy+(S(16)-txtH(f, S(9)))/2, s, S(9), INK3);

		int rowY = hy + S(18) + S(4);
		int rowH = r.y + r.h - S(5) - rowY;
		MemSeg segs[5];
		memSegs(segs);
		float scale = memScale();

		/* Vertical layout for this tall panel: a centered donut on top,
		   then a full-width composition bar + wrapping legend + note below.
		   The donut diameter adapts to the height left after the legend, so
		   the panel fills with a larger ring instead of empty space. */
		int bw = r.w - pad*2;
		int lh = txtH(f, S(9)) + S(2);
		int lines = 1, lw = 0;
		for(int i=0; i<5; i++) {
			char v[32];
			fmtSize(segs[i].bytes, v, sizeof(v));
			char pc[16];
			snprintf(pc, sizeof(pc), "%d%%",
					S_.managed ? (int)(segs[i].bytes*100/S_.managed) : 0);
			int iw = S(7) + S(3) + txtW(f, segs[i].name, S(9)) + S(3) +
				txtW(f, v, S(9)) + S(3) + txtW(f, pc, S(8)) + S(8);
			if(lw + iw > bw && lw > 0) {
				lines++;
				lw = 0;
			}
			lw += iw;
		}
		int bh = S(20); /* composition bar height */
		int noteH = txtH(f, S(8)) + S(2);
		int legendH = bh + S(4) + lines*lh + S(2) + noteH;
		int gap = S(6);
		int donutZoneH = rowH - legendH - gap;
		if(donutZoneH < S(56))
			donutZoneH = S(56);
		int D = donutZoneH - S(6);
		if(D > bw - S(8))
			D = bw - S(8);
		if(D > S(200))
			D = S(200);
		if(D < S(48))
			D = S(48);
		int sc = D * 100 / S(92); /* 100 == the original doubled size */
		int cx = r.x + r.w/2;
		int cy = rowY + donutZoneH/2;
		int R = S(36) * sc / 100, rw = S(14) * sc / 100;
		graph_circle(g, cx, cy, R, rw, TRACK);
		float ufr[4], sum = 0;
		for(int i=0; i<4; i++) {
			ufr[i] = S_.used ? (float)(segs[i].bytes*scale) / (float)S_.used : 0;
			sum += ufr[i];
		}
		if(sum > 0.001f) {
			float ang[4], tot = 0;
			for(int i=0; i<4; i++) {
				float a = ufr[i] > 0.001f ? ufr[i]/sum*360 : 0;
				if(a > 0 && a < 8)
					a = 8;
				ang[i] = a;
				tot += a;
			}
			float off = 0;
			for(int i=0; i<4; i++) {
				if(ang[i] <= 0)
					continue;
				float sweep = ang[i]/tot*360;
				float a0 = 90 - off*3.6f;
				float a1 = a0 - sweep;
				if(sweep >= 359.9f)
					graph_circle(g, cx, cy, R, rw, segs[i].color);
				else
					graph_arc(g, cx, cy, R, rw, normAng(a1), normAng(a0),
							segs[i].color);
				off += sweep/3.6f;
			}
		}
		int pctSz = S(16) * sc / 100;
		if(pctSz > S(32))
			pctSz = S(32);
		int capSz = S(10) * sc / 100;
		int pOff = S(18) * sc / 100;
		int uOff = S(5) * sc / 100;
		snprintf(s, sizeof(s), "%d%%", (int)(S_.memPct + 0.5f));
		txt(g, f, cx - txtW(f, s, pctSz)/2, cy - pOff, s, pctSz, INDIGO);
		txt(g, f, cx - txtW(f, "used", capSz)/2, cy + uOff, "used", capSz, INK3);

		/* full-width stacked bar below the donut */
		int bx = r.x + pad;
		int by = rowY + donutZoneH + gap;
		graph_fill_round(g, bx, by, bw, bh, S(4), TRACK);
		graph_round(g, bx, by, bw, bh, S(4), LW(), LINE());
		int x = bx + LW();
		for(int i=0; i<5; i++) {
			float frac = S_.managed ?
				(float)(segs[i].bytes * (i<4?scale:1.0f)) / S_.managed : 0;
			int w = (int)(frac * (bw-2*LW()));
			if(i == 4)
				w = bx + bw - LW() - x;
			if(w > 0)
				graph_fill_rect(g, x, by+LW(), w, bh-2*LW(), segs[i].color);
			x += w;
		}

		/* legend, wraps as wide as the bar allows */
		int ly = by + bh + S(4);
		int lx = bx;
		for(int i=0; i<5; i++) {
			char v[32];
			fmtSize(segs[i].bytes, v, sizeof(v));
			char pc[16];
			snprintf(pc, sizeof(pc), "%d%%",
					S_.managed ? (int)(segs[i].bytes*100/S_.managed) : 0);
			int iw = S(7) + S(3) + txtW(f, segs[i].name, S(9)) + S(3) +
				txtW(f, v, S(9)) + S(3) + txtW(f, pc, S(8)) + S(8);
			if(lx + iw > bx + bw && lx > bx) {
				lx = bx;
				ly += lh;
			}
			int ty = ly + (lh - txtH(f, S(9)))/2;
			graph_fill_round(g, lx, ly+(lh-S(7))/2, S(7), S(7), S(2), segs[i].color);
			lx += S(10);
			txt(g, f, lx, ty, segs[i].name, S(9), INK2);
			lx += txtW(f, segs[i].name, S(9)) + S(3);
			txt(g, f, lx, ty, v, S(9), INK);
			lx += txtW(f, v, S(9)) + S(3);
			txt(g, f, lx, ty + S(1), pc, S(8), INK3);
			lx += txtW(f, pc, S(8)) + S(8);
		}

		/* note */
		char pa[32], fa[32];
		fmtSize(S_.info.total_usable_mem_size, pa, sizeof(pa));
		fmtSize(S_.firmware, fa, sizeof(fa));
		snprintf(s, sizeof(s), "phys %s · firmware %s · page %uK · slots %u",
				pa, fa, S_.pageSize/1024, S_.maxTask);
		int ny = ly + lh + S(2);
		if(ny + txtH(f, S(8)) <= r.y + r.h - S(3))
			txt(g, f, bx, ny, s, S(8), INK3);
		scanlines(g, r);
	}
	void onTimer(uint32_t fps, uint32_t steps) {
		if((steps % fps) != 0)
			return;
		refresh_sample(steps);
		update();
	}
public:
	MemPanel() {
		setAlpha(true);
	}
};

/* ---- history panel: 60 s CPU/mem lines + radar sweep ---- */
class HistPanel: public Widget {
	uint32_t lastSteps;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		font_t* f = theme->getFont();
		panelBG(g, r);
		int pad = S(6);
		int hy = r.y + S(4);
		drawBadge(g, r.x+pad, hy, 2, GREEN);
		txt(g, f, r.x+pad+S(19), hy+(S(16)-txtH(f, S(11)))/2, "HISTORY", S(11), INK);
		int x = r.x+pad+S(19)+txtW(f, "HISTORY", S(11))+S(6);
		txt(g, f, x, hy+(S(16)-txtH(f, S(8)))/2, "60s", S(8), INK3);

		/* legend right (sized up to read at a glance; swatch centered on text) */
		char s[96];
		int lsz = S(10);
		int lty = hy + (S(16)-txtH(f, lsz))/2;
		int swy = lty + txtH(f, lsz)/2;
		int rx = r.x + r.w - pad;
		snprintf(s, sizeof(s), "MEM %d%%",
				S_.histNum ? (int)(S_.memHist[S_.histNum-1]+0.5f) : 0);
		rx -= txtW(f, s, lsz);
		txt(g, f, rx, lty, s, lsz, MAGENTA);
		rx -= S(12);
		graph_fill_rect(g, rx, swy, S(8), S(2), MAGENTA);
		rx -= S(8);
		snprintf(s, sizeof(s), "CPU %d%%",
				S_.histNum ? (int)(S_.cpuHist[S_.histNum-1]+0.5f) : 0);
		rx -= txtW(f, s, lsz);
		txt(g, f, rx, lty, s, lsz, CYAN);
		rx -= S(12);
		graph_fill_rect(g, rx, swy, S(8), S(2), CYAN);

		int cx0 = r.x + pad;
		int cy0 = hy + S(18) + S(4);
		int cw = r.w - pad*2;
		int ch = r.y + r.h - S(5) - S(13) - cy0;
		if(cw < 8 || ch < 8)
			return;
		int bottom = cy0 + ch - 1;

		/* grid + y labels */
		for(int p=25; p<=75; p+=25) {
			int yy = bottom - p*(ch-1)/100;
			graph_fill_rect(g, cx0, yy, cw, LW(), LINE2());
		}
		txt(g, f, cx0+S(1), cy0, "100", S(8), INK3);
		txt(g, f, cx0+S(1), cy0+ch/2-txtH(f, S(8))/2, "50", S(8), INK3);
		txt(g, f, cx0+S(1), bottom-txtH(f, S(8)), "0", S(8), INK3);

		int n = S_.histNum;
		if(n >= 2) {
			/* CPU filled area (per-column interpolation) */
			for(int px=0; px<cw; px++) {
				float t = (float)px*(n-1)/(cw-1);
				int i0 = (int)t;
				if(i0 >= n-1)
					i0 = n-2;
				float fr = t - i0;
				float v = S_.cpuHist[i0]*(1-fr) + S_.cpuHist[i0+1]*fr;
				int yy = bottom - (int)(v/100.0f*(ch-1));
				graph_fill_rect(g, cx0+px, yy, 1, bottom-yy, argb(34, 0, 229, 255));
			}
			/* memory line: neon glow underlay + bright core, continuous */
			for(int i=0; i<n-1; i++) {
				int x1 = cx0 + i*(cw-1)/(n-1);
				int x2 = cx0 + (i+1)*(cw-1)/(n-1);
				int y1 = bottom - (int)(S_.memHist[i]/100.0f*(ch-1));
				int y2 = bottom - (int)(S_.memHist[i+1]/100.0f*(ch-1));
				graph_wline(g, x1, y1, x2, y2, S(4), argb(40, 255, 46, 136));
				graph_wline(g, x1, y1, x2, y2, S(2), MAGENTA);
			}
			/* CPU line on top */
			for(int i=0; i<n-1; i++) {
				int x1 = cx0 + i*(cw-1)/(n-1);
				int x2 = cx0 + (i+1)*(cw-1)/(n-1);
				int y1 = bottom - (int)(S_.cpuHist[i]/100.0f*(ch-1));
				int y2 = bottom - (int)(S_.cpuHist[i+1]/100.0f*(ch-1));
				graph_wline(g, x1, y1, x2, y2, S(4), argb(40, 0, 229, 255));
				graph_wline(g, x1, y1, x2, y2, S(2), CYAN);
			}
		}

		/* radar sweep lives in drawLive: it animates every timer tick over
		   the cached base frame instead of forcing a full re-render */

		/* footer */
		int fy = r.y + r.h - S(5) - S(13);
		txt(g, f, cx0, fy+(S(13)-txtH(f, S(8)))/2, "-60s → now", S(8), INK3);
		char rate[24], tot[24];
		if(S_.svcRate >= 1000)
			snprintf(rate, sizeof(rate), "%.1fk", S_.svcRate/1000.0f);
		else
			snprintf(rate, sizeof(rate), "%u", S_.svcRate);
		if(S_.svcTotal >= 1000000)
			snprintf(tot, sizeof(tot), "%.1fM", S_.svcTotal/1000000.0f);
		else if(S_.svcTotal >= 1000)
			snprintf(tot, sizeof(tot), "%.1fk", S_.svcTotal/1000.0f);
		else
			snprintf(tot, sizeof(tot), "%u", S_.svcTotal);
		snprintf(s, sizeof(s), "syscall %s/s · total %s", rate, tot);
		txt(g, f, r.x+r.w-pad-txtW(f, s, S(8)),
				fy+(S(13)-txtH(f, S(8)))/2, s, S(8), INK3);
		scanlines(g, r);
	}
	void onTimer(uint32_t fps, uint32_t steps) {
		lastSteps = steps;
		if((steps % fps) == 0) {
			refresh_sample(steps);
			update();
		}
		else if(getWin() != NULL)
			getWin()->repaint(); /* sweep only: present the cached frame */
	}
public:
	HistPanel() {
		lastSteps = 0;
		setAlpha(true);
	}
	/* radar sweep, 6 s per pass, painted over the blitted base frame */
	void drawLive(graph_t* g) {
		grect_t r = getRootArea();
		int pad = S(6);
		int hy = r.y + S(4);
		int cx0 = r.x + pad;
		int cy0 = hy + S(18) + S(4);
		int cw = r.w - pad*2;
		int ch = r.y + r.h - S(5) - S(13) - cy0;
		if(cw < 8 || ch < 8)
			return;
		int bandW = S(36);
		int sx = cx0 + (int)((lastSteps % 24) * (cw + bandW) / 24) - bandW;
		graph_set_clip(g, cx0, cy0, cw, ch);
		for(int k=0; k<bandW; k++) {
			int d = k - bandW/2;
			if(d < 0)
				d = -d;
			int a = 26 - 26*d/(bandW/2);
			if(a > 0)
				graph_fill_rect(g, sx+k, cy0, 1, ch, argb(a, 0, 229, 255));
		}
		graph_set_clip(g, r.x, r.y, r.w, r.h);
	}
};

/* ---- neon sort-segment button ---- */
class SegButton: public Button {
	int key;
	bool active;
	string base;
	string label;
	void paint(graph_t* g, XTheme* theme, const grect_t& r, bool down) {
		font_t* f = theme->getFont();
		uint32_t bg = active ? argb(41, 0, 229, 255) :
			(down ? argb(30, 0, 229, 255) : 0);
		uint32_t bd = active ? argb(140, 0, 229, 255) : argb(36, 0, 229, 255);
		uint32_t fg = active ? CYAN : (down ? INK : INK2);
		if(bg != 0)
			graph_fill_round(g, r.x, r.y, r.w, r.h, S(5), bg);
		if(active || down)
			graph_round(g, r.x, r.y, r.w, r.h, S(5), LW(), bd);
		int size = S(9);
		txt(g, f, r.x+(r.w-txtW(f, label.c_str(), size))/2,
				r.y+(r.h-txtH(f, size))/2, label.c_str(), size, fg);
	}
protected:
	void paintUp(graph_t* g, XTheme* theme, const grect_t& r) {
		paint(g, theme, r, false);
	}
	void paintDown(graph_t* g, XTheme* theme, const grect_t& r) {
		paint(g, theme, r, true);
	}
	void paintDisabled(graph_t* g, XTheme* theme, const grect_t& r) {
		paint(g, theme, r, false);
	}
public:
	SegButton(const char* l, int k) {
		key = k;
		active = false;
		base = l;
		label = l;
		setAlpha(true);
	}
	int getKey() { return key; }
	void sync(bool on, int dir) {
		active = on;
		label = base;
		if(on)
			label += dir < 0 ? " ▼" : " ▲";
		update();
	}
};

/* ---- process table (sticky header, pixel scrolling) ---- */
class ProcTable: public Scrollable {
	struct Col {
		const char* title;
		int w;
		bool fixed;
		bool num;
		int key;
	};
	Col cols[12];
	int colNum;
	bool wide;
	int rowH, headerH, off_y, paintH;

	void addCol(const char* title, int w, bool num, int key) {
		if(colNum >= 12)
			return;
		cols[colNum].title = title;
		cols[colNum].w = w;
		cols[colNum].fixed = w > 0;
		cols[colNum].num = num;
		cols[colNum].key = key;
		colNum++;
	}
	void buildCols() {
		colNum = 0;
		addCol("PID", wide?S(30):S(26), false, 0);
		addCol("NAME", 0, false, 1);
		if(wide) {
			addCol("USER", S(44), false, 2);
			addCol("STATE", S(56), false, 3);
			addCol("CPU", S(76), true, 4);
			addCol("CORE", S(36), true, 5);
			addCol("HEAP", S(46), true, 6);
			addCol("SHM", S(46), true, 7);
			addCol("THR", S(32), true, 8);
			addCol("UPTIME", S(56), true, 9);
		}
		else {
			addCol("STATE", S(44), false, 3);
			addCol("CPU", S(74), true, 4);
			addCol("MEM", S(38), true, 10);
			addCol("AGE", S(44), true, 9);
		}
	}
	void layoutCols() {
		int rest = area.w;
		int flex = 0;
		for(int i=0; i<colNum; i++) {
			if(cols[i].fixed)
				rest -= cols[i].w;
			else
				flex++;
		}
		if(rest < 0)
			rest = 0;
		if(flex > 0)
			rest /= flex;
		for(int i=0; i<colNum; i++) {
			if(!cols[i].fixed)
				cols[i].w = rest;
		}
	}
	void clampOff() {
		paintH = headerH + S_.rowNum*rowH;
		int max = paintH - area.h;
		if(max < 0)
			max = 0;
		if(off_y > max)
			off_y = max;
		if(off_y < 0)
			off_y = 0;
	}

	void drawCell(graph_t* g, font_t* f, const row_t* p, int key, const grect_t& r) {
		char s[128];
		int pad = S(3);
		int size = S(9);
		int y = r.y + (r.h - txtH(f, size))/2;
		switch(key) {
		case 0: /* pid */
			snprintf(s, sizeof(s), "%d", p->pid);
			txt(g, f, r.x+pad, y, s, size, INK3);
			break;
		case 1: { /* name: full path+args when the wide column can fit them,
		             otherwise the short basename (+ thread count when narrow) */
			char disp[PROC_INFO_MAX_CMD_LEN+8];
			int avail = r.w - pad*2;
			if(wide && p->cmd[0] != 0 && txtW(f, p->cmd, S(10)) <= avail)
				snprintf(disp, sizeof(disp), "%s", p->cmd);
			else if(!wide && p->threads > 0)
				snprintf(disp, sizeof(disp), "%s %dt", p->name, p->threads);
			else
				snprintf(disp, sizeof(disp), "%s", p->name);
			int len = strlen(disp);
			if(txtW(f, disp, S(10)) > avail) {
				/* truncate with ellipsis (cmd names are ASCII) */
				while(len > 1 && txtW(f, disp, S(10)) + S(6) > avail) {
					len--;
					disp[len] = 0;
				}
				strcat(disp, "…");
			}
			txt(g, f, r.x+pad, r.y+(r.h-txtH(f, S(10)))/2, disp, S(10), INK);
			break;
		}
		case 2: /* owner */
			txt(g, f, r.x+pad, y, p->owner, size, INK2);
			break;
		case 3: /* state */
			stateText(p, s, sizeof(s));
			txt(g, f, r.x+pad, y, s, size, stateColor(p->state));
			break;
		case 4: { /* cpu: mini bar + xx.x% (core id lives in its own column
		             when wide; only the narrow layout folds it in here) */
			uint32_t c = loadColor(p->cpu);
			if(wide)
				snprintf(s, sizeof(s), "%.1f%%", p->cpu);
			else
				snprintf(s, sizeof(s), "%u:%.1f%%", p->core, p->cpu);
			int nw = txtW(f, s, size);
			int nx = r.x + r.w - pad - nw;
			txt(g, f, nx, y, s, size, c);
			int bw = S(18), bh = S(3);
			int bx = nx - S(3) - bw;
			if(bx >= r.x + pad) {
				int by = r.y + (r.h-bh)/2;
				graph_fill_round(g, bx, by, bw, bh, S(1), argb(23, 255, 255, 255));
				int fw = (int)(bw * (p->cpu > 100 ? 100 : p->cpu) / 100);
				if(fw > 0)
					graph_fill_rect(g, bx, by, fw, bh, c);
			}
			break;
		}
		case 5: /* core */
			snprintf(s, sizeof(s), "C%u", p->core);
			txt(g, f, r.x+r.w-pad-txtW(f, s, size), y, s, size, CYAN);
			break;
		case 6: /* heap */
			fmtSize(p->heap, s, sizeof(s));
			txt(g, f, r.x+r.w-pad-txtW(f, s, size), y, s, size, ROWINK);
			break;
		case 7: /* shm */
			if(p->shm == 0)
				strcpy(s, "-");
			else
				fmtSize(p->shm, s, sizeof(s));
			txt(g, f, r.x+r.w-pad-txtW(f, s, size), y, s, size, ROWINK);
			break;
		case 8: /* threads */
			if(p->threads == 0)
				strcpy(s, "-");
			else
				snprintf(s, sizeof(s), "%d", p->threads);
			txt(g, f, r.x+r.w-pad-txtW(f, s, size), y, s, size, INK2);
			break;
		case 9: /* age */
			fmtAge(p->age, s, sizeof(s));
			txt(g, f, r.x+r.w-pad-txtW(f, s, size), y, s, size, INK2);
			break;
		case 10: /* mem = heap + shm */
			fmtSize(p->heap + p->shm, s, sizeof(s));
			txt(g, f, r.x+r.w-pad-txtW(f, s, size), y, s, size, ROWINK);
			break;
		}
	}

protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		font_t* f = theme->getFont();
		graph_fill_rect(g, r.x, r.y, r.w, r.h, TILEBG);
		/* sticky header */
		graph_fill_rect(g, r.x, r.y, r.w, headerH, CARD2);
		graph_fill_rect(g, r.x, r.y+headerH-LW(), r.w, LW(), argb(56, 0, 229, 255));
		int x = r.x;
		for(int i=0; i<colNum; i++) {
			graph_set_clip(g, x, r.y, cols[i].w, headerH);
			int ty = r.y + (headerH - txtH(f, S(8)))/2;
			if(cols[i].num)
				txt(g, f, x+cols[i].w-S(3)-txtW(f, cols[i].title, S(8)),
						ty, cols[i].title, S(8), INK3);
			else
				txt(g, f, x+S(3), ty, cols[i].title, S(8), INK3);
			x += cols[i].w;
		}
		graph_set_clip(g, r.x, r.y, r.w, r.h);

		int headerBottom = r.y + headerH;
		for(int i=0; i<S_.rowNum; i++) {
			int yr = headerBottom + i*rowH - off_y;
			if(yr + rowH <= headerBottom || yr >= r.y + r.h)
				continue;
			int top = yr > headerBottom ? yr : headerBottom;
			int bot = yr + rowH < r.y + r.h ? yr + rowH : r.y + r.h;
			/* top-1 load tint */
			if(i == 0 && sortKey == 0 && S_.rowNum > 0) {
				int tw = r.w*3/4;
				for(int k=0; k<16; k++) {
					int a = 38 - 38*k/16;
					graph_fill_rect(g, r.x+tw*k/16, top, tw/16+1, bot-top,
							argb(a, 255, 46, 136));
				}
			}
			/* row hairline */
			if(yr + rowH - LW() >= headerBottom && yr + rowH - LW() < r.y + r.h)
				graph_fill_rect(g, r.x, yr+rowH-LW(), r.w, LW(), LINE2());
			const row_t* p = &S_.rows[i];
			x = r.x;
			for(int j=0; j<colNum; j++) {
				graph_set_clip(g, x, top, cols[j].w, bot-top);
				grect_t cr = {x, yr, cols[j].w, rowH};
				drawCell(g, f, p, cols[j].key, cr);
				x += cols[j].w;
			}
		}
		graph_set_clip(g, r.x, r.y, r.w, r.h);
		paintH = headerH + S_.rowNum*rowH;
		updateScroller();
		scanlines(g, r);
	}

	bool onScroll(int step, bool horizontal) {
		if(horizontal)
			return false;
		int old = off_y;
		off_y -= step*rowH*3;
		clampOff();
		return off_y != old;
	}
	bool onScrollPixels(int dx, int dy) {
		(void)dx;
		int old = off_y;
		off_y += dy;
		clampOff();
		if(off_y != old) {
			updateScroller();
			update();
		}
		return true;
	}
	void updateScroller() {
		paintH = headerH + S_.rowNum*rowH;
		setScrollerInfo(paintH, off_y, area.h, false);
	}
	void onResize() {
		layoutCols();
		clampOff();
		updateScroller();
	}
	bool onMouse(xevent_t* ev) {
		bool ret = Scrollable::onMouse(ev);
		if(ev->state == MOUSE_STATE_MOVE) {
			/* natural scrolling: the wheel drags the content itself, so
			 * wheel down moves the list down (earlier rows come back) */
			if(ev->value.mouse.button == MOUSE_BUTTON_SCROLL_UP) {
				scroll(-1, false);
				ret = true;
			}
			else if(ev->value.mouse.button == MOUSE_BUTTON_SCROLL_DOWN) {
				scroll(1, false);
				ret = true;
			}
		}
		return ret;
	}
	void onTimer(uint32_t fps, uint32_t steps) {
		if((steps % fps) != 0)
			return;
		refresh_sample(steps);
		clampOff();
		update();
	}
public:
	ProcTable() {
		colNum = 0;
		wide = false;
		rowH = S(19);
		headerH = S(18);
		off_y = 0;
		paintH = 0;
		setAlpha(true);
		setDragStep(S(19));
		buildCols();
	}
	void setWide(bool w) {
		if(wide == w)
			return;
		wide = w;
		buildCols();
		layoutCols();
		update();
	}
};

/* ---- dark scrollbar ---- */
class DarkScroller: public Scroller {
protected:
	void drawBG(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_round(g, r.x, r.y, r.w, r.h, S(3), 0x660a1220);
	}
	void drawPos(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_round(g, r.x, r.y, r.w, r.h, S(3), 0xaa1f3a52);
		graph_round(g, r.x, r.y, r.w, r.h, S(3), LW(), argb(60, 0, 229, 255));
	}
public:
	DarkScroller(): Scroller(false) {
		setAlpha(true);
	}
};

/* ---- process footer totals ---- */
class ProcFoot: public Widget {
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		font_t* f = theme->getFont();
		graph_fill_rect(g, r.x, r.y, r.w, r.h, PBOT);
		graph_fill_rect(g, r.x, r.y, r.w, LW(), LINE2());
		float cpuSum = 0;
		uint64_t heap = 0, shm = 0;
		int thr = 0;
		for(int i=0; i<S_.rowNum; i++) {
			cpuSum += S_.rows[i].cpu;
			heap += S_.rows[i].heap;
			shm += S_.rows[i].shm;
			thr += S_.rows[i].threads;
		}
		const char* sn = sortKey == 0 ? "LOAD" : sortKey == 1 ? "MEM" : "START";
		char ha[32], sa[32], s[160];
		fmtSize(heap, ha, sizeof(ha));
		fmtSize(shm, sa, sizeof(sa));
		/* "procs" not "CPU": this sums task run time only. The CORES grid
		   and the strip additionally count kernel-on-behalf time (irq/lock
		   overhead is excluded there too), so the totals can differ. */
		snprintf(s, sizeof(s), "%s %s · procs %d%% · heap %s · shm %s · thr %d",
				sn, sortDir < 0 ? "desc" : "asc", (int)(cpuSum+0.5f), ha, sa, thr);
		txt(g, f, r.x+S(3), r.y+S(3), s, S(8), INK3);
		scanlines(g, r);
	}
	void onTimer(uint32_t fps, uint32_t steps) {
		if((steps % fps) != 0)
			return;
		refresh_sample(steps);
		update();
	}
public:
	ProcFoot() {
		setAlpha(true);
	}
};

/* ---- sort wiring ---- */
static ProcTable* g_table = NULL;
static ProcFoot* g_foot = NULL;
static SegButton* g_segs[3] = {NULL, NULL, NULL};

static void syncSegs() {
	for(int i=0; i<3; i++) {
		if(g_segs[i] != NULL)
			g_segs[i]->sync(sortKey == i, sortDir);
	}
}

static void sortClick(Widget* w, xevent_t* ev, void* arg) {
	(void)arg;
	if(ev->state != MOUSE_STATE_CLICK)
		return;
	int key = ((SegButton*)w)->getKey();
	if(sortKey == key)
		sortDir = -sortDir;
	else {
		sortKey = key;
		sortDir = key == 2 ? 1 : -1;
	}
	if(S_.rows != NULL && S_.rowNum > 1)
		qsort(S_.rows, S_.rowNum, sizeof(row_t), rowCmp);
	syncSegs();
	if(g_table != NULL)
		g_table->update();
	if(g_foot != NULL)
		g_foot->update();
}

/* ---- process head: title + counts + sort segment ---- */
class ProcHead: public Container {
	SegButton* segs[3];
	bool wide;
	int segW(int i) {
		if(i == 2)
			return wide ? S(72) : S(62);
		return wide ? S(48) : S(42);
	}
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		font_t* f = theme->getFont();
		graph_fill_rect(g, r.x, r.y, r.w, r.h, PTOP);
		drawBadge(g, r.x, r.y+(r.h-S(16))/2, 3, ORANGE);
		int x = r.x + S(19);
		txt(g, f, x, r.y+(r.h-txtH(f, S(11)))/2, "PROCS", S(11), INK);
		x += txtW(f, "PROCS", S(11)) + S(6);
		int run = 0, slp = 0, wat = 0;
		for(int i=0; i<S_.rowNum; i++) {
			int st = S_.rows[i].state;
			if(st == 5 || st == 6)
				run++;
			else if(st == 2)
				slp++;
			else if(st == 3)
				wat++;
		}
		char s[64];
		snprintf(s, sizeof(s), "%d · run %d · slp %d · wat %d",
				S_.rowNum, run, slp, wat);
		int total = S(4) + segW(0) + segW(1) + segW(2) + S(4);
		int sx = r.x + r.w - total;
		/* never let the count collide with the sort segment */
		if(x + txtW(f, s, S(8)) > sx - S(4))
			snprintf(s, sizeof(s), "%d", S_.rowNum);
		txt(g, f, x, r.y+(r.h-txtH(f, S(8)))/2, s, S(8), INK3);
		/* segment backdrop */
		graph_fill_round(g, sx, r.y, total, r.h, S(6), argb(18, 0, 229, 255));
		graph_round(g, sx, r.y, total, r.h, S(6), LW(), argb(36, 0, 229, 255));
		scanlines(g, r);
	}
	void onLayout() {
		if(area.w <= 0 || area.h <= 0)
			return;
		int total = S(4) + segW(0) + segW(1) + segW(2) + S(4);
		int x = area.w - total + S(2);
		int bh = area.h - S(4);
		for(int i=0; i<3; i++) {
			segs[i]->fix(segW(i), bh);
			segs[i]->moveTo(x, S(2));
			x += segW(i) + S(2);
		}
	}
	void onTimer(uint32_t fps, uint32_t steps) {
		if((steps % fps) != 0)
			return;
		refresh_sample(steps);
		update();
	}
public:
	ProcHead() {
		wide = false;
		setType(FIXED);
		setAlpha(true);
		static const char* labels[3] = {"LOAD", "MEM", "START"};
		for(int i=0; i<3; i++) {
			segs[i] = new SegButton(labels[i], i);
			segs[i]->setEventFunc(sortClick, this);
			add(segs[i]);
			g_segs[i] = segs[i];
		}
		syncSegs();
	}
	void setWide(bool w) {
		if(wide == w)
			return;
		wide = w;
		layout();
		update();
	}
};

/* ---- right process panel ---- */
class ProcPanel: public Container {
	ProcHead* head;
	ProcTable* table;
	DarkScroller* scroller;
	ProcFoot* foot;
	bool wide;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		panelBG(g, r);
	}
	void onLayout() {
		if(area.w <= 0 || area.h <= 0)
			return;
		int pad = S(6);
		head->setArea(pad, S(4), area.w-pad*2, S(21));
		int footH = S(16);
		foot->setArea(pad, area.h-S(5)-footH, area.w-pad*2, footH);
		int ty = S(4) + S(21) + S(2);
		int th = area.h - S(5) - footH - S(2) - ty;
		if(th < 0)
			th = 0;
		int scrW = S(6);
		table->setArea(pad, ty, area.w-pad*2-scrW-S(2), th);
		scroller->setArea(area.w-pad-scrW, ty, scrW, th);
	}
public:
	ProcPanel() {
		wide = false;
		setType(FIXED);
		setAlpha(true);
		head = new ProcHead();
		add(head);
		table = new ProcTable();
		add(table);
		scroller = new DarkScroller();
		add(scroller);
		table->setScrollerV(scroller);
		foot = new ProcFoot();
		add(foot);
		g_table = table;
		g_foot = foot;
	}
	void setWide(bool w) {
		if(wide == w)
			return;
		wide = w;
		head->setWide(w);
		table->setWide(w);
	}
};

/* ---- dashboard root layout ---- */
class Dashboard: public Container {
	Strip* strip;
	CoresPanel* cores;
	MemPanel* mem;
	HistPanel* hist;
	ProcPanel* proc;
	int lastWide;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		/* the root paints the window scrim; only the glows live here */
		/* faint corner glows: cyan top-left, magenta bottom-right */
		int band = S(50);
		for(int i=0; i<band && i<r.h; i++) {
			int a = 6 - 6*i/band;
			if(a > 0)
				graph_fill_rect(g, r.x, r.y+i, r.w, 1, argb(a, 0, 229, 255));
			int j = r.y + r.h - 1 - i;
			if(j >= r.y && a > 0)
				graph_fill_rect(g, r.x, j, r.w, 1, argb(a, 255, 46, 136));
		}
	}
	void onLayout() {
		if(area.w <= 0 || area.h <= 0)
			return;
		bool wide = area.w >= S(860);
		if((int)wide != lastWide) {
			lastWide = wide;
			strip->setWide(wide);
			proc->setWide(wide);
		}
		int padX = S(6), padY = S(5), gap = S(4);
		int stripH = S(24);
		int leftW = wide ? S(348) : S(306);
		/* the process list keeps every column intact: reserve its full
		   minimum (plus the column gap) before the cores column may grow */
		int maxLeftW = area.w - padX*2 - gap - procMinW(wide);
		if(maxLeftW < S(108))
			maxLeftW = S(108); /* tiny-screen floor: keep the left column alive */
		if(leftW > maxLeftW)
			leftW = maxLeftW;
		strip->setArea(padX, padY, area.w-padX*2, stripH);
		int bodyY = padY + stripH + gap;
		int bodyH = area.h - bodyY - S(6);
		if(bodyH < 0)
			bodyH = 0;
		g_coresLay = coresLayout(S_.cores, leftW, maxLeftW, bodyH);
		leftW = g_coresLay.leftW;
		int coresH = g_coresLay.panelH;
		/* left column below the core grid is shared by memory + history.
		   History is an auxiliary trend band, so keep it compact (it used to
		   swallow all remaining height and dominate the column); the memory
		   panel centers its donut/bar and absorbs the rest gracefully.
		   The process list always keeps the right side at full height. */
		int avail = bodyH - coresH - gap*2;
		if(avail < S(232))
			avail = S(232);
		int histH = avail * 2 / 5;
		if(histH > S(150))
			histH = S(150);
		if(histH < S(72))
			histH = S(72);
		int memH = avail - histH;
		if(memH < S(150))
			memH = S(150);
		int histY = bodyY + coresH + gap + memH + gap;
		cores->setArea(padX, bodyY, leftW, coresH);
		mem->setArea(padX, bodyY+coresH+gap, leftW, memH);
		hist->setArea(padX, histY, leftW, histH);
		int px = padX + leftW + gap;
		proc->setArea(px, bodyY, area.w-padX-px, bodyH);
	}
public:
	Dashboard() {
		lastWide = -1;
		setType(FIXED);
		setAlpha(true);
		strip = new Strip();
		add(strip);
		cores = new CoresPanel();
		add(cores);
		mem = new MemPanel();
		add(mem);
		hist = new HistPanel();
		add(hist);
		proc = new ProcPanel();
		add(proc);
	}
	/* the window paints these two live overlays over the cached frame */
	Strip* getStrip() { return strip; }
	HistPanel* getHist() { return hist; }
};

/* ---- window: 640x480 logical minimum ---- */
class SysMonWin: public WidgetWin {
	graph_t* frame;
	Dashboard* dash;
	/*deferred min-size clamp: on_resize runs under the paint lock, so it
	  only records the target; onTimer (event loop) performs the resize*/
	bool clampPending;
	int32_t clampW, clampH;
protected:
	/* The dashboard is expensive to render (supersampled rounded corners,
	   per-pixel donut arcs, per-scanline gradients, per-cell text measurement)
	   but its data only changes at 1 Hz; the 4 fps timer exists solely for the
	   pulse dot and radar sweep. In full-repaint alpha mode every widget
	   update() dirties the whole chain to the root, so letting those two
	   animations call update() re-rendered the entire window 4x per second
	   (~76% of a core on 8gen3). Instead the fully composited base frame is
	   cached offscreen and re-rendered only when something is actually dirty
	   (data tick, input, resize, theme); animation ticks just blit the cache
	   and paint the two live overlays on top. The base is still composited
	   exactly once per render from a cleared canvas, so translucent fills
	   never stack (the reason this app cannot use partial-repaint mode). */
	void onRepaint(graph_t* g) {
		RootWidget* r = getRoot();
		if(r == NULL || g == NULL)
			return;
		if(frame == NULL || frame->w != g->w || frame->h != g->h) {
			if(frame != NULL)
				graph_free(frame);
			frame = graph_new(NULL, g->w, g->h);
			r->markFull();
		}
		if(xwin->xinfo != NULL && xwin->xinfo->update_theme)
			r->markFull();

		if(frame != NULL && frame->buffer != NULL) {
			/* rebuild only when something changed: the base implementation
			   wipes the canvas and repaints the whole tree (full alpha mode),
			   which is exactly the expensive pass we want at data rate.
			   Animation ticks skip it and reuse the cached pixels. */
			if(r->isDirty())
				WidgetWin::onRepaint(frame);
			graph_blt(frame, 0, 0, g->w, g->h, g, 0, 0, g->w, g->h);
			if(dash != NULL) {
				if(theme.getFont() == NULL)
					theme.loadSystem();
				dash->getStrip()->drawLive(g, theme.getFont());
				dash->getHist()->drawLive(g);
			}
		}
		else {
			/* cache allocation failed: degrade to the legacy direct path */
			WidgetWin::onRepaint(g);
		}
		xwin_set_damage(xwin, NULL);
		r->clearDamage();
	}
	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		/*the deferred min-size clamp runs here in the event loop, never
		  under the paint lock (see clampMinSize)*/
		if(clampPending) {
			clampPending = false;
			if(getRoot() != NULL)
				getRoot()->resizeTo(clampW, clampH);
			resizeTo(clampW, clampH);
		}
	}
	void onResize(void) {
		/*schedule the min-size clamp; the resize itself is deferred to
		  onTimer so it never runs under the paint lock*/
		clampMinSize();
		WidgetWin::onResize();
	}
	bool clampMinSize() {
		xwin_t* cw = getCWin();
		if(cw->xinfo->state == XWIN_STATE_MAX)
			return false;
		grect_t desk;
		if(x_get_desktop_space(getDisplayIndex(), &desk) != 0)
			return false;
		/*geometry not published yet: decoration overhead unknown, skip
		  clamping to avoid an unreachable resize target (see setup)*/
		if(cw->xinfo->winr.h <= 0)
			return false;
		int32_t minW = S(640);
		int32_t minH = S(480);
		/*Cap the minimum to the REACHABLE workspace so the target is always
		  attainable and the clamp converges in a single resize instead of
		  re-firing from on_resize on every rebuild (recursive resize churn).
		  The decoration eats into the desktop; once the outer rect already
		  spans the desktop the window cannot grow, so the current workspace
		  is the hard ceiling there. (see setup.cc clampMinSize)*/
		int32_t decoH = cw->xinfo->winr.h - cw->xinfo->wsr.h;
		int32_t decoW = cw->xinfo->winr.w - cw->xinfo->wsr.w;
		if(decoH < 0)
			decoH = 0;
		if(decoW < 0)
			decoW = 0;
		if(minW > desk.w - decoW)
			minW = desk.w - decoW;
		if(minH > desk.h - decoH)
			minH = desk.h - decoH;
		if(cw->xinfo->winr.w >= desk.w && minW > cw->xinfo->wsr.w)
			minW = cw->xinfo->wsr.w;
		if(cw->xinfo->winr.h >= desk.h && minH > cw->xinfo->wsr.h)
			minH = cw->xinfo->wsr.h;
		int32_t w = cw->xinfo->wsr.w;
		int32_t h = cw->xinfo->wsr.h;
		if(w >= minW && h >= minH)
			return false;
		if(w < minW)
			w = minW;
		if(h < minH)
			h = minH;
		/*defer the resize to the event loop: resizing here would re-enter
		  xwin_repaint under the paint lock. Record the target; onTimer
		  applies it once. (see setup.cc clampMinSize)*/
		clampW = w;
		clampH = h;
		clampPending = true;
		return true;
	}
public:
	SysMonWin() {
		frame = NULL;
		dash = NULL;
		clampPending = false;
		clampW = 0;
		clampH = 0;
	}
	~SysMonWin() {
		if(frame != NULL)
			graph_free(frame);
	}
	void setDashboard(Dashboard* d) { dash = d; }
};

/* ---- transparent root: fixed scrim, never paints a theme background ---- */
class GlassRoot: public RootWidget {
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		(void)theme;
		/* fixed translucent scrim independent of the active theme (like the
		   calendar app); a theme switch reloads basic.bgColor, but the root
		   ignores it. The alpha keeps the window in alpha mode so the WM
		   frost shows through. */
		graph_fill_rect(g, r.x, r.y, r.w, r.h, FIELD);
	}
public:
	GlassRoot() { setAlpha(true); }
};

int main(int argc, char** argv) {
	X x;
	g_cn = font_new("system-cn", true);
	refresh_sample(0);

	SysMonWin win;
	XTheme* theme = win.getTheme();
	theme->basic.bgColor = FIELD; /* matches the fixed scrim the root paints */
	theme->basic.fgColor = INK;
	RootWidget* root = new GlassRoot();
	root->setAlpha(true);
	win.setRoot(root);
	root->setType(Container::VERTICAL);
	/* full repaints (no partial mode): alpha children must repaint over a
	   freshly restored parent surface, else translucent fills stack up.
	   SysMonWin caches that fully composited frame so the 4 fps animation
	   ticks do not re-render it (see SysMonWin::onRepaint). */
	Dashboard* dash = new Dashboard();
	root->add(dash);
	win.setDashboard(dash);

	/* prefer a wide first impression, capped by the actual screen */
	xscreen_info_t scr;
	X::getScreenInfo(scr, -1);
	uint32_t w = S(880), h = S(560);
	if(scr.size.w > 0 && w > (uint32_t)scr.size.w)
		w = scr.size.w;
	if(scr.size.h > 0 && h > (uint32_t)(scr.size.h - S(32)))
		h = scr.size.h > S(32) ? scr.size.h - S(32) : scr.size.h;

	win.open(&x, -1, -1, -1, w, h, "SYS//MONITOR", XWIN_STYLE_NORMAL);
	win.setTimer(4);
	widgetXRun(&x, &win);
	return 0;
}