/*
 * svcinfo.c - curses view of the kernel syscall counters.
 *
 * Reads sys_state_t via SYS_GET_SYS_STATE (same source as the original
 * one-shot listing), sorts services by call count descending, renders
 * them in two column-major columns with pagination, and refreshes once
 * per second. A '*' marks services called since the previous refresh.
 *
 * Rendering uses libcurses. Input is poll-gated raw reads instead of
 * curses getch(): EwokOS console read() blocks whenever the input
 * buffer is empty regardless of VMIN, so nodelay getch() would hang the
 * loop. Both key encodings are accepted: the EwokOS GUI consoles
 * (consoled/xterm) deliver arrows as single bytes (keydef.h: up=5,
 * down=24, left=19, right=4), while telnet/ssh terminals send VT100
 * ESC sequences.
 *
 * A failed initscr falls back to the one-shot sorted plain-text listing;
 * `svcinfo -l` requests it explicitly for pipes/scripts.  `svcinfo -2`
 * is the same one-shot data rendered in two column-major columns with
 * NO pagination (every service on one page).  `svcinfo -j` dumps the
 * sorted sample as JSON for the web dashboard (www/svcinfo.html), which
 * mirrors the curses layout, computes the per-second rates/'*' activity
 * between polls and redraws once per second.
 * NOTE: EwokOS sshd sessions are pipes, not char ttys, so isatty() is 0
 * even under ssh -tt; gating curses on isatty would force the plain
 * listing there. Instead curses is always attempted (like vim/wificonf)
 * and `svcinfo -l` explicitly requests the one-shot plain listing.
 */
#include <procinfo.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <ewoksys/syscall.h>
#include <ewoksys/sys.h>
#include <ewoksys/kernel_tic.h>
#include <curses.h>

static const char* svc_name(int32_t code) {
    switch(code) {
    case SYS_NONE:
        return "none";
    case SYS_KPRINT:
        return "kprint";
    case SYS_MALLOC_EXPAND:
        return "malloc_expand";
    case SYS_MALLOC_RELEASE:
        return "malloc_release";
    case SYS_MALLOC_SIZE:
        return "malloc_size";
    case SYS_FREE:
        return "free";
    case SYS_EXEC_ELF:
        return "exec_elf";
    case SYS_FORK:
        return "fork";
    case SYS_THREAD:
        return "thread";
    case SYS_YIELD:
        return "yield";
    case SYS_WAIT_PID:
        return "wait_pid";
    /* not a syscall: SYS_WAIT_PID's "parked, re-check" return value */
    case SYS_WAIT_PID_AGAIN:
        return "wait_pid_again";
    case SYS_USLEEP:
        return "usleep";
    case SYS_EXIT:
        return "exit";
    case SYS_DETACH:
        return "detach";
    case SYS_BLOCK:
        return "block";
    case SYS_WAKEUP:
        return "wakeup";
    case SYS_SIGNAL_SETUP:
        return "signal_setup";
    case SYS_SIGNAL:
        return "signal";
    case SYS_SIGNAL_END:
        return "signal_end";
    case SYS_GET_PID:
        return "get_pid";
    case SYS_GET_THREAD_ID:
        return "get_thread_id";
    case SYS_IPC_PING:
        return "ipc_ping";
    case SYS_IPC_READY:
        return "ipc_ready";
    case SYS_PROC_GET_CMD:
        return "proc_get_cmd";
    case SYS_PROC_GET_UID:
        return "proc_get_uid";
    case SYS_PROC_SET_UID:
        return "proc_set_uid";
    case SYS_PROC_SHM_GET:
        return "shm_alloc";
    case SYS_PROC_SHM_MAP:
        return "shm_map";
    case SYS_PROC_SHM_UNMAP:
        return "shm_unmap";
    case SYS_PROC_SHM_CTRL:
        return "shm_ctrl";
    case SYS_GET_SYS_INFO:
        return "get_sys_info";
    case SYS_GET_SYS_STATE:
        return "get_sys_state";
    case SYS_GET_VSYSCALL_INFO:
        return "get_vsyscall_info";
    case SYS_GET_PROC:
        return "get_proc";
    case SYS_GET_PROCS_NUM:
        return "get_procs_num";
    case SYS_GET_PROCS:
        return "get_procs";
    case SYS_MEM_MAP:
        return "mem_map";
    case SYS_MEM_MAP_NOCACHE:
        return "mem_map_nocache";
    case SYS_V2P:
        return "v2p";
    case SYS_P2V:
        return "p2v";
    case SYS_IPC_SETUP:
        return "ipc_setup";
    case SYS_IPC_CALL:
        return "ipc_call";
    case SYS_IPC_GET_ARG:
        return "ipc_get_arg";
    case SYS_IPC_SET_RETURN:
        return "ipc_set_return";
    case SYS_IPC_GET_RETURN:
        return "ipc_get_return";
    case SYS_IPC_END:
        return "ipc_end";
    case SYS_IPC_DISABLE:
        return "ipc_disable";
    case SYS_IPC_ENABLE:
        return "ipc_enable";
    case SYS_CORE_READY:
        return "core_ready";
    case SYS_CORE_PID:
        return "core_pid";
    case SYS_GET_KEVENT:
        return "get_kevent";
    case SYS_INTR_SETUP:
        return "intr_setup";
    case SYS_INTR_END:
        return "intr_end";
    case SYS_SEMAPHORE_ALLOC:
        return "semaphore_alloc";
    case SYS_SEMAPHORE_FREE:
        return "semaphore_free";
    case SYS_SEMAPHORE_ENTER:
        return "semaphore_enter";
    case SYS_SEMAPHORE_TRY_ENTER:
        return "semaphore_try_enter";
    case SYS_SEMAPHORE_QUIT:
        return "semaphore_quit";
    case SYS_SOFT_INT:
        return "soft_int";
    case SYS_PROC_GET_GID:
        return "proc_get_gid";
    case SYS_PROC_SET_GID:
        return "proc_set_gid";
    case SYS_DMA_ALLOC:
        return "dma_alloc";
    case SYS_DMA_FREE:
        return "dma_free";
    case SYS_DMA_PHY_ADDR:
        return "dma_phy_addr";
    case SYS_ALLOC_PHY_CONTIG:
        return "alloc_phy_contig";
    case SYS_FREE_PHY_CONTIG:
        return "free_phy_contig";
    case SYS_RESERVED2:
        return "reserved2";
    case SYS_MMIO_RW:
        return "mmio_rw";
    case SYS_PROC_PRIORITY:
        return "proc_priority";
    case SYS_SHM_PHY_ADDR:
        return "shm_phy_addr";
    case SYS_BLOCK_TIMEOUT:
        return "block_timeout";
    case SYS_SEMAPHORE_ENTER_TIMEOUT:
        return "semaphore_enter_timeout";
    case SYS_SEMAPHORE_ALLOC_COUNT:
        return "semaphore_alloc_count";
    case SYS_SEMAPHORE_GET_COUNT:
        return "semaphore_get_count";
    case SYS_RESERVED1:
        return "reserved1";
    case SYS_CAP_MINT:
        return "cap_mint";
    case SYS_CAP_REVOKE:
        return "cap_revoke";
    case SYS_CAP_GRANT:
        return "cap_grant";
    case SYS_CAP_GET:
        return "cap_get";
    case SYS_CAP_POLICY_ADD:
        return "cap_policy_add";
    case SYS_CACHE_SYNC:
        return "cache_sync";
    case SYS_MMAP_ANON:
        return "mmap_anon";
    case SYS_MPROTECT:
        return "mprotect";
    case SYS_MUNMAP:
        return "munmap";
    case SYS_IDLE_WFI:
        return "idle_wfi";
    case SYS_PLATFORM_CTL:
        return "platform_ctl";
    case SYS_MEM_UNMAP:
        return "mem_unmap";
    case SYS_KLOCK_STATS:
        return "klock_stats";
    }
    return "unknown";
}

/* ---------------- data ---------------- */

static uint32_t svc_cnt[SYS_CALL_NUM];
static uint32_t svc_rate[SYS_CALL_NUM];
static uint32_t svc_pct[SYS_CALL_NUM];
static int order[SYS_CALL_NUM];
static uint32_t total;
static uint32_t total_rate;
static bool first_sample = true;
static int page;
static volatile sig_atomic_t quit_flag;
static bool dirty = true;

static void on_signal(int sig) {
    (void)sig;
    quit_flag = 1;
}

static int cmp_order(const void* a, const void* b) {
    int ia = *(const int*)a;
    int ib = *(const int*)b;
    /* call count descending; ties keep the syscall number order so the
       list does not shuffle between refreshes */
    if(svc_cnt[ia] != svc_cnt[ib])
        return svc_cnt[ia] > svc_cnt[ib] ? -1 : 1;
    return ia - ib;
}

static void refresh_data(void) {
    sys_state_t st;
    syscall1(SYS_GET_SYS_STATE, (ewokos_addr_t)&st);

    uint32_t prev_total = total;
    total = st.svc_total;
    for(int i = 0; i < SYS_CALL_NUM; i++) {
        uint32_t c = st.svc_counter[i];
        /* unsigned subtraction wraps correctly even if a counter rolls */
        svc_rate[i] = first_sample ? 0 : (c - svc_cnt[i]);
        svc_cnt[i] = c;
        svc_pct[i] = total ? (uint32_t)((uint64_t)c * 100 / total) : 0;
        order[i] = i;
    }
    total_rate = first_sample ? 0 : (total - prev_total);
    first_sample = false;

    qsort(order, SYS_CALL_NUM, sizeof(order[0]), cmp_order);
    dirty = true;
}

/* ---------------- plain fallback (pipes / no curses) ---------------- */

static void plain_list(void) {
    refresh_data();
    printf("  #  SVC  TIMES      %%  TYPE  (sorted by calls)\n"
           "----------------------------------\n");
    for(int i = 0; i < SYS_CALL_NUM; i++) {
        int c = order[i];
        printf("%3d  %-4d %-10u %2u%%  %s\n", i + 1, c, svc_cnt[c], svc_pct[c], svc_name(c));
    }
    printf("\ntotal:  %u\n", total);
}

/* `svcinfo -2`: one-shot two-column listing, column-major like the
 * curses view (left column holds the first half of the sorted list),
 * but all services on a single page -- no pagination.  One-shot means
 * no per-second rate sample, so the rate/'*' columns are omitted. */
static void plain_list2(void) {
    refresh_data();
    int half = (SYS_CALL_NUM + 1) / 2;
    printf("svcinfo  total: %u  (%d services, sorted by calls)\n",
            total, SYS_CALL_NUM);
    printf("  # %-28s %9s %4s |   # %-28s %9s %4s\n",
            "SERVICE", "CALLS", "%", "SERVICE", "CALLS", "%");
    for(int r = 0; r < half; r++) {
        int li = r;
        int ri = half + r;
        int lc = order[li];
        printf("%3d %-28s %9u %3u%%",
                li + 1, svc_name(lc), svc_cnt[lc], svc_pct[lc]);
        if(ri < SYS_CALL_NUM) {
            int rc = order[ri];
            printf(" | %3d %-28s %9u %3u%%",
                    ri + 1, svc_name(rc), svc_cnt[rc], svc_pct[rc]);
        }
        printf("\n");
    }
}

/* `svcinfo -j`: one-shot JSON sample (sorted like the curses view) for
 * the web dashboard; rates/'*' are derived client-side between polls. */
static void json_list(void) {
    refresh_data();
    printf("{\"total\":%u,\"services\":[", total);
    for(int i = 0; i < SYS_CALL_NUM; i++) {
        int c = order[i];
        printf("%s{\"name\":\"%s\",\"calls\":%u,\"pct\":%u}",
                i ? "," : "", svc_name(c), svc_cnt[c], svc_pct[c]);
    }
    printf("]}\n");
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

static void draw(void) {
    int rows, cols;
    getmaxyx(stdscr, rows, cols);

    erase();
    if(rows < 8 || cols < 40) {
        draw_line(0, A_BOLD, "svcinfo: terminal too small (need 40x8)");
        refresh();
        return;
    }

    int page_rows = rows - 4;         /* data rows: 2 .. rows-3 */
    int per_page = page_rows * 2;
    int pages = (SYS_CALL_NUM + per_page - 1) / per_page;
    if(page >= pages)
        page = pages - 1;
    if(page < 0)
        page = 0;

    int colw = (cols - 1) / 2;        /* left col 0..colw-1, divider colw */
    bool wide = colw >= 50;           /* wide terminals get a rate column */
    /* row: '*'(1) + rank(3) + ' '(1) + name + ' '(1) + calls(9) + ' '(1)
       + pct(4) [+ ' '(1) + rate(10) when wide] */
    int namew = colw - (wide ? 31 : 20);
    if(namew < 8)
        namew = 8;
    if(namew > 28)
        namew = 28;

    char line[160];
    snprintf(line, sizeof(line), " svcinfo  total: %u (+%u/s)  page %d/%d  sorted by calls",
            total, total_rate, page + 1, pages);
    draw_line(0, A_BOLD, line);

    /* column headers */
    char hdr[80];
    snprintf(hdr, sizeof(hdr), " %3s %-*.*s %9s %4s", "#", namew, namew,
            "SERVICE", "CALLS", "%");
    move(1, 0);
    clrtoeol();
    attron(A_UNDERLINE);
    addnstr(hdr, colw);
    move(1, colw + 1);
    addnstr(hdr, cols - colw - 2);
    attroff(A_UNDERLINE);

    /* vertical divider */
    for(int r = 2; r < rows - 2; r++)
        mvaddch(r, colw, ACS_VLINE);

    /* entries, column-major: left column first, then right */
    for(int col = 0; col < 2; col++) {
        for(int r = 0; r < page_rows; r++) {
            int idx = page * per_page + col * page_rows + r;
            if(idx >= SYS_CALL_NUM)
                break;
            int c = order[idx];
            char act = svc_rate[c] > 0 ? '*' : ' ';
            if(wide) {
                snprintf(line, sizeof(line), "%c%3d %-*.*s %9u %3u%% %8u/s",
                        act, idx + 1, namew, namew, svc_name(c),
                        svc_cnt[c], svc_pct[c], svc_rate[c]);
            }
            else {
                snprintf(line, sizeof(line), "%c%3d %-*.*s %9u %3u%%",
                        act, idx + 1, namew, namew, svc_name(c),
                        svc_cnt[c], svc_pct[c]);
            }
            int x = col * (colw + 1);
            move(2 + r, x);
            if(idx == 0)
                attron(A_BOLD);   /* the busiest service */
            addnstr(line, colw);
            if(idx == 0)
                attroff(A_BOLD);
        }
    }

    snprintf(line, sizeof(line), " page %d/%d  (%d services, 1s refresh, '*'=active)",
            page + 1, pages, SYS_CALL_NUM);
    draw_line(rows - 2, 0, line);
    draw_line(rows - 1, A_REVERSE,
            " Left/Right,n/p,Up/Dn:page  Home/End:first/last  q/ESC:quit ");
    refresh();
}

/* ---------------- input ---------------- */

/* poll-gated raw key reader. Returns a curses KEY_* code for navigation
   keys, the raw byte otherwise, -1 on timeout (loop tick), -2 to ignore,
   -3 when stdin is gone (pipe EOF/HUP: quit instead of spinning).
   Accepts both EwokOS console single-byte arrows and VT100 sequences. */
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

    /* EwokOS GUI consoles deliver arrows as single bytes (keydef.h) */
    switch(c) {
    case 5:   return KEY_UP;
    case 24:  return KEY_DOWN;
    case 19:  return KEY_LEFT;
    case 4:   return KEY_RIGHT;
    case 0xF0: return KEY_HOME;
    case 0xF1: return KEY_END;
    default: break;
    }
    if(c != 0x1b)
        return c;

    /* ESC: a sequence follows within a few ms, a lone ESC quits */
    if(poll(&pfd, 1, 60) <= 0)
        return 0x1b;
    if(read(0, &c, 1) != 1)
        return 0x1b;
    if(c != '[' && c != 'O')
        return 0x1b;
    if(poll(&pfd, 1, 60) <= 0)
        return 0x1b;
    if(read(0, &c, 1) != 1)
        return 0x1b;

    switch(c) {
    case 'A': return KEY_UP;
    case 'B': return KEY_DOWN;
    case 'C': return KEY_RIGHT;
    case 'D': return KEY_LEFT;
    case 'H': return KEY_HOME;
    case 'F': return KEY_END;
    default: break;
    }
    /* CSI number sequences: 5~=PgUp 6~=PgDn 1~/7~=Home 4~/8~=End */
    if(c >= '0' && c <= '9') {
        int num = c - '0';
        while(poll(&pfd, 1, 60) > 0) {
            if(read(0, &c, 1) != 1)
                break;
            if(c == '~')
                break;
            if(c >= '0' && c <= '9')
                num = num * 10 + (c - '0');
        }
        switch(num) {
        case 5: return KEY_PPAGE;
        case 6: return KEY_NPAGE;
        case 1: case 7: return KEY_HOME;
        case 4: case 8: return KEY_END;
        default: return -2;
        }
    }
    return -2;
}

static void handle_key(int k) {
    switch(k) {
    case KEY_LEFT:
    case KEY_PPAGE:
    case KEY_UP:
    case 'p':
        if(page > 0)
            page--;
        dirty = true;
        break;
    case KEY_RIGHT:
    case KEY_NPAGE:
    case KEY_DOWN:
    case 'n':
    case ' ':
        page++;               /* clamped in draw() */
        dirty = true;
        break;
    case KEY_HOME:
        page = 0;
        dirty = true;
        break;
    case KEY_END:
        page = 1 << 20;       /* clamped to the last page in draw() */
        dirty = true;
        break;
    case 'q':
    case 0x1b:
        quit_flag = 1;
        break;
    default:
        break;
    }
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
    /* `svcinfo -l`: one-shot sorted plain listing for pipes/scripts */
    if(argc > 1 && strcmp(argv[1], "-l") == 0) {
        plain_list();
        return 0;
    }
    /* `svcinfo -2`: one-shot two-column full listing (no pagination) */
    if(argc > 1 && strcmp(argv[1], "-2") == 0) {
        plain_list2();
        return 0;
    }
    /* `svcinfo -j`: one-shot JSON sample for the web dashboard */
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
        else if(k >= 0)
            handle_key(k);
    }

    endwin();
    return 0;
}
