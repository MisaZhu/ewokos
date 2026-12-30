/*
 * sysinfo.c - curses system dashboard.
 *
 * Same data sources as the original one-shot listing: sys_info_t via
 * sys_get_sys_info() (machine info + per-core runtime occupancy, the
 * core_idles/procs/kernels fields are usec-per-second clamped to 1e6)
 * and sys_state_t via SYS_GET_SYS_STATE (memory accounting, uptime,
 * syscall counters). Refreshes once per second.
 *
 * Layout: title bar, MEMORY panel (usage bar + breakdown) beside a
 * CPU CORES panel (per-core busy bars, wrapped into several columns
 * when there are more cores than panel rows), then a full-width
 * PHYSICAL MAP section. Rendering uses libcurses; input is poll-gated
 * raw reads
 * (EwokOS console read() blocks on an empty buffer regardless of VMIN,
 * so nodelay getch() would hang). Both key encodings are accepted:
 * EwokOS GUI consoles deliver single-byte keys, telnet/ssh VT100 ESC
 * sequences. sshd sessions are pipes (isatty() == 0 even with -tt), so
 * curses is always attempted like vim/wificonf; `sysinfo -l` requests
 * the original plain-text listing for pipes/scripts, and a failed
 * initscr falls back to it as well.  `sysinfo -j` dumps the same
 * refreshed sample as JSON for the web dashboard (www/sysinfo.html),
 * which mirrors this curses layout and redraws once per second.
 */
#include <stdlib.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <ewoksys/syscall.h>
#include <ewoksys/sys.h>
#include <ewoksys/kernel_tic.h>
#include <sysinfo.h>
#include <curses.h>

static inline uint32_t addr_hi(ewokos_addr_t v) {
    /* widen first: on 32-bit targets ewokos_addr_t is 32 bits and a
       direct >>32 is undefined (and warns) */
    return (uint32_t)(((uint64_t)v) >> 32);
}

static inline uint32_t addr_lo(ewokos_addr_t v) {
    return (uint32_t)(v & 0xffffffffu);
}

/* one-decimal size description: get_mem_size_desc() rounds whole MB up,
   which hides small DMA/shm occupancy; keep the fraction here instead */
static const char* mem_desc(ewokos_addr_t size, char* ret, uint32_t len) {
    if(size >= 1024ULL*1024*1024)
        snprintf(ret, len, "%llu.%lluG",
                (unsigned long long)(size >> 30),
                (unsigned long long)(((size & 0x3fffffffULL) * 10) >> 30));
    else if(size >= 1024ULL*1024)
        snprintf(ret, len, "%llu.%lluM",
                (unsigned long long)(size >> 20),
                (unsigned long long)(((size & 0xfffffULL) * 10) >> 20));
    else if(size >= 1024)
        snprintf(ret, len, "%lluK", (unsigned long long)(size >> 10));
    else
        snprintf(ret, len, "%lluB", (unsigned long long)size);
    return ret;
}

/* one-decimal count description for syscall totals (not bytes) */
static const char* cnt_desc(uint32_t v, char* ret, uint32_t len) {
    if(v >= 1000000000u)
        snprintf(ret, len, "%u.%uG", v / 1000000000u, (v % 1000000000u) / 100000000u);
    else if(v >= 1000000u)
        snprintf(ret, len, "%u.%uM", v / 1000000u, (v % 1000000u) / 100000u);
    else if(v >= 1000u)
        snprintf(ret, len, "%u.%uK", v / 1000u, (v % 1000u) / 100u);
    else
        snprintf(ret, len, "%u", v);
    return ret;
}

static inline uint32_t percent(ewokos_addr_t used, ewokos_addr_t total) {
    /* 64-bit intermediate: on 32-bit targets used*100 overflows above ~42MB */
    return (total > 0) ? (uint32_t)((uint64_t)used * 100 / total) : 0;
}

/* ---------------- data ---------------- */

typedef struct {
    sys_info_t info;
    sys_state_t st;
    ewokos_addr_t kernel_span;
    ewokos_addr_t core;
    ewokos_addr_t core_base;
    ewokos_addr_t allocable_span;
    ewokos_addr_t usable_end;
    ewokos_addr_t reserved;
    ewokos_addr_t reserved_end;
    ewokos_addr_t heap_ram;
    ewokos_addr_t managed;
    ewokos_addr_t fw_reserved;
    ewokos_addr_t kmalloc_cap;
    ewokos_addr_t kmalloc_used;
    ewokos_addr_t free_allocable;
    ewokos_addr_t used_allocable;
    ewokos_addr_t free_total;
    ewokos_addr_t used_total;
    ewokos_addr_t gap;
} stats_t;

static stats_t cur;
static uint32_t svc_rate;
static bool first_sample = true;
static volatile sig_atomic_t quit_flag;
static bool dirty = true;

static void on_signal(int sig) {
    (void)sig;
    quit_flag = 1;
}

static void refresh_data(void) {
    sys_info_t sys_info;
    sys_state_t sys_state;
    sys_get_sys_info(&sys_info);
    syscall1(SYS_GET_SYS_STATE, (ewokos_addr_t)&sys_state);

    uint32_t prev_svc = cur.st.svc_total;
    cur.info = sys_info;
    cur.st = sys_state;
    svc_rate = first_sample ? 0 : (sys_state.svc_total - prev_svc);
    first_sample = false;

    /* Exact accounting over MANAGED RAM (kernel core + heap pages actually
       handed to the allocator) - same model as the original listing:
       usable = managed + firmware-reserved holes + top reserved hole.
       The sys_dma range is NOT a carve-out: dma_used / shm bytes are a
       breakdown OF the allocable usage, never added on top of it. */
    cur.kernel_span = sys_info.allocable_phy_mem_base - sys_info.phy_offset;
    /* Honest kernel footprint: the core when the BSP reports it, otherwise
       the whole reserved prefix below the heap. The firmware hand-off gap
       below the core is NOT kernel memory. */
    cur.core = sys_state.kernel_ram ? sys_state.kernel_ram : cur.kernel_span;
    cur.core_base = sys_info.kernel_core_base ? sys_info.kernel_core_base :
        (sys_info.allocable_phy_mem_base - cur.core);
    cur.gap = (sys_state.kernel_ram != 0 && cur.kernel_span > cur.core) ?
        (cur.kernel_span - cur.core) : 0;
    cur.allocable_span = sys_info.allocable_phy_mem_top - sys_info.allocable_phy_mem_base;
    /* Top reserved hole: with discontiguous DRAM the span reaches PAST
       phy_offset + usable, so clamp. */
    cur.usable_end = sys_info.phy_offset + sys_info.total_usable_mem_size;
    cur.reserved = (cur.usable_end > sys_info.allocable_phy_mem_top) ?
        (cur.usable_end - sys_info.allocable_phy_mem_top) : 0;
    cur.reserved_end = (cur.usable_end > sys_info.allocable_phy_mem_top) ?
        cur.usable_end : sys_info.allocable_phy_mem_top;
    /* Firmware-owned holes inside the allocable span are never appended
       to the allocator, so they must not be reported as "used". They are
       not OS overhead either: the OS never manages these pages, so the
       MEMORY panel (used/free over managed RAM) does not list them; the
       PHYSICAL MAP describes them as firmware-owned address holes. */
    cur.heap_ram = sys_state.allocable_ram;
    if(cur.heap_ram == 0 || cur.heap_ram > cur.allocable_span)
        cur.heap_ram = cur.allocable_span;
    cur.managed = cur.core + cur.heap_ram;
    cur.fw_reserved = (sys_info.total_usable_mem_size > cur.managed) ?
        (sys_info.total_usable_mem_size - cur.managed) : 0;
    cur.kmalloc_cap = sys_info.kmalloc_size;
    cur.kmalloc_used = (cur.kmalloc_cap > sys_state.mem.kfree) ?
        (cur.kmalloc_cap - sys_state.mem.kfree) : 0;
    /* free 1K chunks sit in split pages that left the whole-page free list,
       so they must be added back for the exact free capacity */
    cur.free_allocable = sys_state.mem.free + sys_state.free_1k;
    cur.used_allocable = (cur.heap_ram > cur.free_allocable) ?
        (cur.heap_ram - cur.free_allocable) : 0;
    cur.free_total = cur.free_allocable + sys_state.mem.kfree;
    cur.used_total = (cur.managed > cur.free_total) ?
        (cur.managed - cur.free_total) : 0;
    dirty = true;
}

/* ---------------- plain fallback (-l / no curses) ---------------- */

static void plain_list(void) {
    refresh_data();
    sys_info_t* sys_info = &cur.info;
    sys_state_t* sys_state = &cur.st;

    char s[16][32];
    mem_desc(sys_info->total_phy_mem_size, s[0], 31);
    mem_desc(sys_info->total_usable_mem_size, s[1], 31);
    mem_desc(cur.used_total, s[2], 31);
    mem_desc(cur.core, s[3], 31);
    mem_desc(cur.kmalloc_used, s[4], 31);
    mem_desc(cur.kmalloc_cap, s[5], 31);
    mem_desc(sys_state->mem.kfree, s[6], 31);
    mem_desc(sys_info->sys_dma.size, s[7], 31);
    mem_desc(sys_state->dma_used, s[8], 31);
    mem_desc(sys_state->mem.shared, s[9], 31);
    mem_desc(cur.reserved, s[10], 31);
    mem_desc(cur.free_allocable, s[11], 31);
    mem_desc(cur.heap_ram, s[12], 31);
    mem_desc(cur.managed, s[13], 31);
    mem_desc(cur.fw_reserved, s[14], 31);
    mem_desc(cur.gap, s[15], 31);
    char used_alloc[32], mmio[32];
    mem_desc(cur.used_allocable, used_alloc, 31);
    mem_desc(sys_info->mmio.size, mmio, 31);

    printf(
        "machine            %s\n"
        "arch               %s-%dk\n"
        "cores              %u\n"
        "phy mem size       %s\n"
        "usable mem size    %s\n"
        "mem used           %s/%s (%u%%)\n",
        sys_info->machine,
        sys_info->arch, sys_info->page_size/1024,
        sys_info->cores,
        s[0], s[1],
        s[2], s[13], percent(cur.used_total, cur.managed));
    printf("kernel mem         phy:0x%08x%08x ~ 0x%08x%08x (%s)\n",
        addr_hi(cur.core_base), addr_lo(cur.core_base),
        addr_hi(cur.core_base + cur.core), addr_lo(cur.core_base + cur.core),
        s[3]);
    if(cur.fw_reserved > 0) {
        /* firmware-owned, never managed by the OS: an address-map fact,
           not a consumption item - kept out of the used/free accounting.
           folds the hand-off gap detail in (gap>0 implies fw_reserved>0) */
        ewokos_addr_t holes = (cur.fw_reserved > cur.gap) ?
            (cur.fw_reserved - cur.gap) : 0;
        char hbuf[32];
        mem_desc(holes, hbuf, 31);
        printf("firmware owned     %s (hand-off %s + fw holes %s; never allocable, not OS usage)\n",
            s[14], s[15], hbuf);
    }
    printf(
        "  kmalloc          used %s/%s (free %s)\n"
        "  dma              phy:0x%08x%08x,V:0x%08x%08x range %s, used %s (%u%%)\n"
        "  shm              %s\n"
        "reserved mem       phy:0x%08x%08x ~ 0x%08x%08x (%s)\n"
        "allocable mem      phy:0x%08x%08x ~ 0x%08x%08x (free %s/%s, used %s)\n"
        "mmio               phy:0x%08x%08x,V:0x%08x%08x (%s)\n",
        s[4], s[5], s[6],
        addr_hi(sys_info->sys_dma.phy_base), addr_lo(sys_info->sys_dma.phy_base),
        addr_hi(sys_info->sys_dma.v_base), addr_lo(sys_info->sys_dma.v_base),
        s[7], s[8], percent(sys_state->dma_used, sys_info->sys_dma.size),
        s[9],
        addr_hi(sys_info->allocable_phy_mem_top), addr_lo(sys_info->allocable_phy_mem_top),
        addr_hi(cur.reserved_end), addr_lo(cur.reserved_end),
        s[10],
        addr_hi(sys_info->allocable_phy_mem_base), addr_lo(sys_info->allocable_phy_mem_base),
        addr_hi(sys_info->allocable_phy_mem_top), addr_lo(sys_info->allocable_phy_mem_top),
        s[11], s[12], used_alloc,
        addr_hi(sys_info->mmio.phy_base), addr_lo(sys_info->mmio.phy_base),
        addr_hi(sys_info->mmio.v_base), addr_lo(sys_info->mmio.v_base),
        mmio);
}

/* ---------------- JSON feed (-j, web dashboard) ---------------- */

/* 16-hex-digit physical address, widened first so 32-bit targets print
   the same 0x%08x%08x shape the curses view uses */
static void hex16(ewokos_addr_t v, char* ret) {
    snprintf(ret, 17, "%08x%08x", addr_hi(v), addr_lo(v));
}

static void json_list(void) {
    refresh_data();
    char hb[17], he[17], db[17], dv[17], mb[17], mv[17], rb[17], re[17];
    hex16(cur.core_base, hb);
    hex16(cur.info.allocable_phy_mem_base, he);
    hex16(cur.info.sys_dma.phy_base, db);
    hex16(cur.info.sys_dma.v_base, dv);
    hex16(cur.info.mmio.phy_base, mb);
    hex16(cur.info.mmio.v_base, mv);
    hex16(cur.info.allocable_phy_mem_top, rb);
    hex16(cur.reserved_end, re);

    printf("{\"machine\":\"%s\",\"arch\":\"%s\",\"page_k\":%u,"
            "\"cores\":%u,\"uptime_us\":%llu,\"svc_total\":%u,\"core_busy\":[",
            cur.info.machine, cur.info.arch, cur.info.page_size/1024,
            cur.info.cores, (unsigned long long)cur.st.kernel_usec,
            cur.st.svc_total);
    uint32_t cores = cur.info.cores;
    if(cores > MAX_CORE_NUM)
        cores = MAX_CORE_NUM;
    for(uint32_t i = 0; i < cores; i++) {
        uint32_t busy = cur.info.core_procs[i]/10000 + cur.info.core_kernels[i]/10000;
        if(busy > 100)
            busy = 100;
        printf("%s%u", i ? "," : "", busy);
    }
    printf("],\"mem\":{\"used\":%llu,\"managed\":%llu,\"core\":%llu,"
            "\"heap_used\":%llu,\"heap_total\":%llu,"
            "\"kmalloc_used\":%llu,\"kmalloc_cap\":%llu,"
            "\"dma_used\":%llu,\"dma_size\":%llu,\"shm\":%llu,"
            "\"firmware\":%llu,\"free\":%llu,\"free_alloc\":%llu,"
            "\"phy_total\":%llu,\"usable\":%llu,"
            "\"reserved\":%llu,\"gap\":%llu},",
            (unsigned long long)cur.used_total,
            (unsigned long long)cur.managed,
            (unsigned long long)cur.core,
            (unsigned long long)(cur.used_total > cur.core ? cur.used_total - cur.core : 0),
            (unsigned long long)cur.heap_ram,
            (unsigned long long)cur.kmalloc_used,
            (unsigned long long)cur.kmalloc_cap,
            (unsigned long long)cur.st.dma_used,
            (unsigned long long)cur.info.sys_dma.size,
            (unsigned long long)cur.st.mem.shared,
            (unsigned long long)cur.fw_reserved,
            (unsigned long long)cur.free_total,
            (unsigned long long)cur.free_allocable,
            (unsigned long long)cur.info.total_phy_mem_size,
            (unsigned long long)cur.info.total_usable_mem_size,
            (unsigned long long)cur.reserved,
            (unsigned long long)cur.gap);
    printf("\"map\":{\"core_base\":\"%s\",\"alloc_base\":\"%s\","
            "\"alloc_top\":\"%s\",\"reserved_end\":\"%s\","
            "\"dma_phy\":\"%s\",\"dma_v\":\"%s\","
            "\"mmio_phy\":\"%s\",\"mmio_v\":\"%s\"}}\n",
            hb, he, rb, re, db, dv, mb, mv);
}

/* ---------------- drawing ---------------- */

static void draw_line(int row, int attr, const char* s) {
    if(row < 0 || row >= LINES)
        return;
    move(row, 0);
    clrtoeol();
    if(attr)
        attron(attr);
    addnstr(s, COLS - 1);
    if(attr)
        attroff(attr);
}

/* horizontal occupancy bar: [████....] filling pct of width (solid block) */
/* Bar colors: pair 1 = white BACKGROUND (fill), pair 2 = black dots.
   The fill is a solid white block: a space on a white bg pair. A_REVERSE
   is deliberately NOT used - turning reverse off forces curses to emit
   sgr0, which re-establishes color BEFORE bold, and gterminal resolves
   SGR 30 without the bold latch to pure black (invisible dots). With a
   bg pair the fill->dots transition is color-only, A_BOLD stays latched
   across the whole bar, and gterminal renders SGR 1;30 as gray 0x666666
   (external terminals: bright black). */
static int bar_color = 0;

static void draw_bar(int row, int x, int width, uint32_t pct) {
    if(width < 1 || row < 0 || row >= LINES || x < 0 || x >= COLS)
        return;
    if(pct > 100)
        pct = 100;
    int fill = (int)((uint64_t)width * pct / 100);
    move(row, x);
    /* attrset (not attron): replaces the whole attribute word, so switching
       color pairs never ORs pair bits together; color_set/wcolor_set are
       HAVE_WCHAR-only in this curses build and unavailable here */
    attrset(A_BOLD);
    addch('[');
    attrset(A_BOLD | (bar_color ? COLOR_PAIR(1) : A_REVERSE));
    for(int i = 0; i < fill && x + 1 + i < COLS - 1; i++)
        addch(' ');
    attrset(bar_color ? (A_BOLD | COLOR_PAIR(2)) : A_NORMAL);
    for(int i = fill; i < width && x + 1 + i < COLS - 1; i++)
        addch('.');
    attrset(A_NORMAL);
    if(x + width + 1 < COLS)
        addch(']');
}

/* CPU panel body: rows 2..9 hold the per-core bars (the MEMORY panel
   beside it is exactly as tall), row 10 the average. The PHYSICAL MAP
   rule sits right below, so cores beyond these rows wrap into extra
   columns instead of running down into it. */
#define CPU_PANEL_ROWS 8
#define CPU_LABEL_FULL 7        /* " coreNN" */
#define CPU_LABEL_SHORT 3       /* " NN" */
#define CPU_BAR_MAX 10
#define CPU_BAR_MIN 3
/* cell = label, gap, [bar], gap, "100%", column gap */
#define CPU_CELL_EXTRA 9

static void uptime_desc(uint64_t usec, char* ret, uint32_t len) {
    uint64_t sec = usec / 1000000ULL;
    uint32_t h = (uint32_t)(sec / 3600);
    uint32_t m = (uint32_t)((sec % 3600) / 60);
    uint32_t s = (uint32_t)(sec % 60);
    if(h > 0)
        snprintf(ret, len, "%uh%02um", h, m);
    else if(m > 0)
        snprintf(ret, len, "%um%02us", m, s);
    else
        snprintf(ret, len, "%us", s);
}

static void draw(void) {
    int rows, cols;
    getmaxyx(stdscr, rows, cols);
    char line[224], a[32], b[32], c[32];

    erase();
    if(rows < 18 || cols < 60) {
        draw_line(0, A_BOLD, "sysinfo: terminal too small (need 60x18)");
        refresh();
        return;
    }

    int colw = (cols - 1) / 2;        /* left panel 0..colw-1, divider colw */
    uint32_t cores = cur.info.cores;
    if(cores > MAX_CORE_NUM)
        cores = MAX_CORE_NUM;

    /* title: machine / arch / cores / uptime / syscall throughput */
    char up[24], svc[24], rate[24];
    uptime_desc(cur.st.kernel_usec, up, sizeof(up));
    cnt_desc(cur.st.svc_total, svc, sizeof(svc));
    cnt_desc(svc_rate, rate, sizeof(rate));
    snprintf(line, sizeof(line), " sysinfo  %s  %s-%uk  %u cores  up %s  svc %s (+%s/s)",
            cur.info.machine, cur.info.arch, cur.info.page_size/1024,
            cur.info.cores, up, svc, rate);
    draw_line(0, A_BOLD, line);

    /* panel headers */
    move(1, 0);
    clrtoeol();
    attron(A_UNDERLINE);
    addnstr(" MEMORY", colw);
    move(1, colw + 1);
    addnstr(" CPU CORES", cols - colw - 2);
    attroff(A_UNDERLINE);

    /* MEMORY panel: usage headline + bar + breakdown */
    uint32_t mem_pct = percent(cur.used_total, cur.managed);
    mem_desc(cur.used_total, a, sizeof(a));
    mem_desc(cur.managed, b, sizeof(b));
    snprintf(line, sizeof(line), " used         %s/%s (%u%%)", a, b, mem_pct);
    draw_line(2, A_BOLD, line);
    draw_bar(3, 1, colw - 3, mem_pct);

    mem_desc(cur.core, a, sizeof(a));
    snprintf(line, sizeof(line), " kernel       %s", a);
    draw_line(4, 0, line);
    /* heap row shows used/total so the headline reconciles visibly:
       used = kernel + heap-used. At 0.1G rounding heap-total vs free
       looked identical and hid the ~tens-of-MB heap usage. */
    ewokos_addr_t heap_used = (cur.used_total > cur.core) ?
        (cur.used_total - cur.core) : 0;
    mem_desc(heap_used, a, sizeof(a));
    mem_desc(cur.heap_ram, b, sizeof(b));
    snprintf(line, sizeof(line), " heap         %s/%s", a, b);
    draw_line(5, 0, line);
    /* kmalloc/dma/shm are subsets OF heap-used, not additive siblings:
       kmalloc's main window claims general heap pages (km_expand ->
       kalloc_page), the dma range is a constraint over the heap, and shm
       segments are contiguous runs of general RAM. Indenting them under
       the heap row shows the containment; values stay in the shared
       column so the breakdown never reads as a sum. */
    mem_desc(cur.kmalloc_used, a, sizeof(a));
    mem_desc(cur.kmalloc_cap, b, sizeof(b));
    snprintf(line, sizeof(line), "   kmalloc    %s/%s", a, b);
    draw_line(6, 0, line);
    mem_desc(cur.st.dma_used, a, sizeof(a));
    mem_desc(cur.info.sys_dma.size, b, sizeof(b));
    snprintf(line, sizeof(line), "   dma        %s/%s (%u%%)", a, b,
            percent(cur.st.dma_used, cur.info.sys_dma.size));
    draw_line(7, 0, line);
    mem_desc(cur.st.mem.shared, a, sizeof(a));
    snprintf(line, sizeof(line), "   shm        %s", a);
    draw_line(8, 0, line);
    /* firmware-owned holes are NOT OS memory: the OS never manages them,
       so they stay out of the used/free breakdown (used + free = managed)
       and are described objectively in the PHYSICAL MAP section instead */
    mem_desc(cur.free_total, a, sizeof(a));
    snprintf(line, sizeof(line), " free         %s", a);
    draw_line(9, 0, line);

    /* CPU panel: per-core busy bars (run_usec fields are usec-per-second,
       clamped to 1e6 by the kernel, so /10000 gives percent directly).
       Up to CPU_PANEL_ROWS cores keep the single-column look; more wrap
       column-major into balanced columns sharing the panel width. The
       cell degrades as columns get narrower: the bare core number
       replaces the " coreN" label once that label would shrink the
       bar, then the bar itself goes (label + percent only). */
    int pw = cols - colw - 2;         /* panel spans colw+1 .. cols-2 */
    int ncol = ((int)cores + CPU_PANEL_ROWS - 1) / CPU_PANEL_ROWS;
    int max_col = pw / (CPU_LABEL_SHORT + 6);   /* narrowest cell: no bar */
    if(ncol > max_col)
        ncol = max_col;
    if(ncol < 1)
        ncol = 1;
    int shown = (int)cores;
    if(shown > ncol * CPU_PANEL_ROWS)
        shown = ncol * CPU_PANEL_ROWS;
    int per_col = (shown + ncol - 1) / ncol;
    int cw = pw / ncol;
    int lw = CPU_LABEL_FULL;
    int bw = cw - lw - CPU_CELL_EXTRA;
    if(ncol > 1 && bw < CPU_BAR_MAX) {
        lw = CPU_LABEL_SHORT;
        bw = cw - lw - CPU_CELL_EXTRA;
    }
    if(bw > CPU_BAR_MAX)
        bw = CPU_BAR_MAX;
    if(bw < CPU_BAR_MIN)
        bw = 0;

    uint32_t busy_sum = 0;
    for(uint32_t i = 0; i < cores; i++) {
        uint32_t p = cur.info.core_procs[i] / 10000;
        uint32_t k = cur.info.core_kernels[i] / 10000;
        uint32_t busy = p + k;
        if(busy > 100)
            busy = 100;
        busy_sum += busy;
        if((int)i >= shown)
            continue;       /* still counted in the average */
        int r = 2 + (int)i % per_col;
        int x = colw + 1 + ((int)i / per_col) * cw;
        if(lw == CPU_LABEL_FULL)
            snprintf(line, sizeof(line), " core%u", i);
        else
            snprintf(line, sizeof(line), " %2u", i);
        move(r, x);
        addnstr(line, lw);
        x += lw + 1;
        if(bw > 0) {
            draw_bar(r, x, bw, busy);
            x += bw + 3;
        }
        snprintf(line, sizeof(line), "%3u%%", busy);
        move(r, x);
        addnstr(line, 4);
    }
    if(cores > 0) {
        if(shown < (int)cores)
            snprintf(line, sizeof(line), " avg busy %3u%% (+%d hidden)",
                    busy_sum / cores, (int)cores - shown);
        else
            snprintf(line, sizeof(line), " avg busy %3u%%", busy_sum / cores);
        move(2 + per_col, colw + 1);
        addnstr(line, pw);
    }

    /* panel divider AFTER the panel text: draw_line() clrtoeol() would
       erase a divider painted first (it only survived on the bar row) */
    for(int r = 1; r <= 9; r++)
        mvaddch(r, colw, ACS_VLINE);

    /* PHYSICAL MAP section: full-width rule with a tee where the panel
       divider meets it */
    for(int x = 0; x < cols - 1; x++)
        mvaddch(11, x, ACS_HLINE);
    mvaddch(11, colw, ACS_BTEE);
    draw_line(12, A_BOLD, " PHYSICAL MAP");

    mem_desc(cur.core, a, sizeof(a));
    snprintf(line, sizeof(line), " kernel    0x%08x%08x ~ 0x%08x%08x (%s)",
            addr_hi(cur.core_base), addr_lo(cur.core_base),
            addr_hi(cur.core_base + cur.core), addr_lo(cur.core_base + cur.core), a);
    draw_line(13, 0, line);

    mem_desc(cur.free_allocable, a, sizeof(a));
    mem_desc(cur.heap_ram, b, sizeof(b));
    snprintf(line, sizeof(line), " allocable 0x%08x%08x ~ 0x%08x%08x (free %s/%s)",
            addr_hi(cur.info.allocable_phy_mem_base),
            addr_lo(cur.info.allocable_phy_mem_base),
            addr_hi(cur.info.allocable_phy_mem_top),
            addr_lo(cur.info.allocable_phy_mem_top), a, b);
    draw_line(14, 0, line);

    /* dma/mmio rows: base addresses only. Their sizes carry no meaning
       here (sys_dma is a reachability constraint over general RAM, mmio
       is a fixed window); dma occupancy still shows in the MEMORY panel */
    snprintf(line, sizeof(line), " dma_base  phy 0x%08x%08x V 0x%08x%08x",
            addr_hi(cur.info.sys_dma.phy_base), addr_lo(cur.info.sys_dma.phy_base),
            addr_hi(cur.info.sys_dma.v_base), addr_lo(cur.info.sys_dma.v_base));
    draw_line(15, 0, line);

    snprintf(line, sizeof(line), " mmio_base phy 0x%08x%08x V 0x%08x%08x",
            addr_hi(cur.info.mmio.phy_base), addr_lo(cur.info.mmio.phy_base),
            addr_hi(cur.info.mmio.v_base), addr_lo(cur.info.mmio.v_base));
    draw_line(16, 0, line);

    int r = 17;
    if(cur.fw_reserved > 0 && r < rows - 2) {
        /* objective address-map detail: firmware-owned = hand-off gap
           below the core + firmware-reserved holes inside the allocable
           span. None of it is OS-managed, so it is never counted as usage. */
        ewokos_addr_t holes = (cur.fw_reserved > cur.gap) ?
            (cur.fw_reserved - cur.gap) : 0;
        mem_desc(cur.fw_reserved, a, sizeof(a));
        mem_desc(cur.gap, b, sizeof(b));
        mem_desc(holes, c, sizeof(c));
        snprintf(line, sizeof(line), " fw-owned  %s (hand-off %s + fw holes %s; not OS memory)",
                a, b, c);
        draw_line(r++, 0, line);
    }
    if(cur.reserved > 0 && r < rows - 2) {
        mem_desc(cur.reserved, a, sizeof(a));
        snprintf(line, sizeof(line), " reserved  0x%08x%08x ~ 0x%08x%08x (%s)",
                addr_hi(cur.info.allocable_phy_mem_top),
                addr_lo(cur.info.allocable_phy_mem_top),
                addr_hi(cur.reserved_end), addr_lo(cur.reserved_end), a);
        draw_line(r++, 0, line);
    }
    /* hand-off gap detail already folded into the fw-owned row above */

    /* footer: totals not shown elsewhere + help */
    mem_desc(cur.info.total_phy_mem_size, a, sizeof(a));
    mem_desc(cur.info.total_usable_mem_size, b, sizeof(b));
    mem_desc(cur.managed, c, sizeof(c));
    snprintf(line, sizeof(line), " phy %s  usable %s  managed %s  (1s refresh)", a, b, c);
    draw_line(rows - 2, 0, line);
    draw_line(rows - 1, A_REVERSE, " q/ESC:quit  -l:plain listing ");
    refresh();
}

/* ---------------- input ---------------- */

/* poll-gated raw key reader. Returns the raw byte, -1 on timeout (loop
   tick), -3 when stdin is gone (pipe EOF/HUP: quit instead of spinning).
   Accepts EwokOS console single-byte keys and VT100 ESC sequences. */
static int read_key(void) {
    struct pollfd pfd;
    pfd.fd = 0;
    pfd.events = POLLIN;
    pfd.revents = 0;
    if(poll(&pfd, 1, 50) <= 0)
        return -1;
    if(pfd.revents & (POLLHUP | POLLERR | POLLNVAL))
        return -3;

    unsigned char c;
    ssize_t n = read(0, &c, 1);
    if(n == 0)
        return -3;
    if(n != 1)
        return -1;
    if(c != 0x1b)
        return c;

    /* ESC: a sequence follows within a few ms, a lone ESC quits */
    if(poll(&pfd, 1, 60) <= 0)
        return 0x1b;
    if(read(0, &c, 1) != 1)
        return 0x1b;
    if(c != '[' && c != 'O')
        return 0x1b;
    /* drain the rest of the sequence; navigation keys are not used here */
    while(poll(&pfd, 1, 60) > 0) {
        if(read(0, &c, 1) != 1)
            break;
        if((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '~')
            break;
    }
    return -2;
}

static void check_resize(void) {
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    if(ioctl(0, TIOCGWINSZ, &ws) != 0)
        return;
    if(ws.ws_row > 0 && ws.ws_col > 0 &&
            (ws.ws_row != LINES || ws.ws_col != COLS)) {
        resizeterm(ws.ws_row, ws.ws_col);
        clearok(stdscr, TRUE);
        dirty = true;
    }
}

/* ---------------- main ---------------- */

int main(int argc, char** argv) {
    /* `sysinfo -l`: original one-shot plain listing for pipes/scripts */
    if(argc > 1 && strcmp(argv[1], "-l") == 0) {
        plain_list();
        return 0;
    }
    /* `sysinfo -j`: one-shot JSON sample for the web dashboard */
    if(argc > 1 && strcmp(argv[1], "-j") == 0) {
        json_list();
        return 0;
    }

    /* the EwokOS shell does not export TERM; the compiled-in xterm
       entry matches what consoled/xterm (gterminal) understand */
    const char* term = getenv("TERM");
    if(term == NULL || term[0] == 0)
        setenv("TERM", "xterm", 1);

    if(initscr() == NULL) {
        plain_list();
        return 0;
    }
    cbreak();
    noecho();
    curs_set(0);

    /* white-on-default fill / gray dots; -1 background keeps the terminal's
       own backdrop (no black box behind the bar on themed terminals) */
    if(has_colors() && start_color() == OK && use_default_colors() == OK) {
        init_pair(1, COLOR_BLACK, COLOR_WHITE);
        init_pair(2, COLOR_BLACK, -1);
        bar_color = 1;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    refresh_data();

    uint64_t next_refresh = 0;
    while(!quit_flag) {
        uint64_t now = kernel_tic_ms(0);
        if(now >= next_refresh) {
            refresh_data();
            check_resize();
            next_refresh = now + 1000;
        }
        if(dirty) {
            draw();
            dirty = false;
        }
        int k = read_key();
        if(k == -3)
            quit_flag = 1;      /* stdin closed (ssh session gone) */
        else if(k == 'q' || k == 0x1b)
            quit_flag = 1;
    }

    endwin();
    return 0;
}
