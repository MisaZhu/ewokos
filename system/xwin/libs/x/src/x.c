#include <x/xwin.h>
#include <x/x.h>
#include <ewoksys/ipc.h>
#include <ewoksys/vfs.h>
#include <ewoksys/syscall.h>
#include <ewoksys/thread.h>
#include <ewoksys/proc.h>
#include <ewoksys/vdevice.h>
#include <tinyjson/tinyjson.h>
#include <ewoksys/cmain.h>
#include <ewoksys/basic_math.h>
#include <ewoksys/klog.h>
#include <font/font.h>
#include <ewoksys/proc.h>
#include <sys/shm.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <string.h>
#include <signal.h>
#include <stdio.h>
#include <setenv.h>

#ifdef __cplusplus
extern "C" {
#endif

/* VFS_EVT_RD is sticky. Clear only an observed wake, then let the
 * caller poll the event queue again. Clearing before parking loses input
 * queued between the last empty poll and this wait (including while an
 * on_loop timer was running). A timeout must leave any late edge intact. */
static void x_wait_ready(uint32_t node, uint32_t timeout_usec) {
    int result = timeout_usec ?
        vfs_block_by_node_timeout(node, VFS_EVT_RD, timeout_usec) :
        vfs_block(node, VFS_EVT_RD);
    if(result == 0)
        vfs_clear_poll_events(node, VFS_EVT_RD);
}

static int x_get_event(x_t* x, int xserv_pid, xevent_t* ev, bool block) {
    proto_t out;
    PF->init(&out);
    if(dev_cntl_by_pid(xserv_pid, X_DCNTL_GET_EVT, NULL, &out) != 0) {
        PF->clear(&out);
        return -1;
    }	

    int res =  proto_read_int(&out);
    if(res == 0) {
        proto_read_to(&out, ev, sizeof(xevent_t));
    }
    PF->clear(&out);

    if(res != 0 && block) {
        if(x->evt_node == 0) {
            PF->init(&out);
            if(dev_cntl_by_pid(xserv_pid, X_DCNTL_GET_EVT_NODE, NULL, &out) == 0)
                x->evt_node = (uint32_t)proto_read_int(&out);
            PF->clear(&out);
        }

        if(x->evt_node != 0) {
            x_wait_ready(x->evt_node, 0);
        }
        else {
            usleep(1000);
        }
    }

    return res;
}

static bool x_pop_event(x_t* x, xevent_t* ev) {
    if(x == NULL || ev == NULL)
        return false;
    ipc_disable();
    x_event_t* node = x->event_head;
    if(node == NULL) {
        ipc_enable();
        return false;
    }
    x->event_head = node->next;
    if(x->event_head == NULL)
        x->event_tail = NULL;
    memcpy(ev, &node->event, sizeof(xevent_t));
    free(node);
    ipc_enable();
    return true;
}

void x_push_event(x_t* x, xevent_t* ev) {
    if(x == NULL || ev == NULL)
        return;
    x_event_t* node = (x_event_t*)malloc(sizeof(x_event_t));
    if(node == NULL)
        return;
    memset(node, 0, sizeof(x_event_t));
    memcpy(&node->event, ev, sizeof(xevent_t));
    ipc_disable();
    if(x->event_tail == NULL) {
        x->event_head = node;
        x->event_tail = node;
    }
    else {
        x->event_tail->next = node;
        x->event_tail = node;
    }
    ipc_enable();
}

/*One /dev/x per process, so a file-static pid cache is not a simplification -
  it is the same assumption x_run() already makes when it resolves the pid once
  before entering its loop.  x_poll_event() is meant to be called every pass of
  a foreign event loop, and dev_get_pid() is an IPC round trip, so re-resolving
  it per call would dominate the cost of the poll itself.  A stale or failed
  lookup is re-resolved on the next call rather than cached, which is why the
  cache is only written on success.*/
static int _xserv_pid = -1;

static int x_xserv_pid(void) {
    if(_xserv_pid < 0)
        _xserv_pid = dev_get_pid("/dev/x");
    return _xserv_pid;
}

/*Timed, event-driven idle wait for event loops that also drive timers (the
  widget++ on_loop path).  Instead of a blind usleep() between polls, park on
  the event node for up to timeout_usec: an incoming event from xserverd's
  vfs_wakeup() releases us early, so input latency no longer waits out the
  whole timer cadence.*/
void x_wait_event_timeout(x_t* x, uint32_t timeout_usec) {
    if(x == NULL || timeout_usec == 0 || x->event_head != NULL || x->terminated)
        return;

    int xserv_pid = x_xserv_pid();
    if(xserv_pid < 0) {
        usleep(timeout_usec);
        return;
    }

    if(x->evt_node == 0) {
        proto_t out;
        PF->init(&out);
        if(dev_cntl_by_pid(xserv_pid, X_DCNTL_GET_EVT_NODE, NULL, &out) == 0)
            x->evt_node = (uint32_t)proto_read_int(&out);
        PF->clear(&out);
    }

    if(x->evt_node != 0) {
        x_wait_ready(x->evt_node, timeout_usec);
    }
    else {
        usleep(timeout_usec);
    }
}

int x_poll_event(x_t* x, xevent_t* ev) {
    if(x == NULL || ev == NULL)
        return -1;

    /*Locally queued events first, exactly as x_run() does: x_push_event() is
      how a client synthesizes an event for itself (xwin_repaint_req() is the
      in-tree example), and those must not be starved by the server's queue.*/
    if(x_pop_event(x, ev))
        return 0;

    int xserv_pid = x_xserv_pid();
    if(xserv_pid < 0)
        return -1;

    /*block = false.  The blocking form parks on x->evt_node with vfs_block(),
      which has no timeout, so a foreign loop that also drives timers would
      stall for as long as the window server stayed quiet.  Callers that want
      to idle should sleep between polls; x_run() itself only blocks when the
      app registered no on_loop callback at all.*/
    return x_get_event(x, xserv_pid, ev, false);
}

void xwin_dispatch_event(x_t* x, xevent_t* ev) {
    (void)x;
    if(ev == NULL)
        return;

    /*the server only echoes a window's shm handle in ev->win, so resolve it
      against the process-wide window registry: menus, submenus and dialogs are
      extra windows beyond main/prompt and must still receive their mouse and
      focus events.*/
    xwin_t* xwin = xwin_find_by_handle(ev->win);
    if(xwin == NULL)
        return;
    if(xwin->fd < 0 || xwin->xinfo == NULL)
        return;

    if(ev->type == XEVT_WIN) {
        xwin_event_handle(xwin, ev);
    }
    else if(xwin->on_event != NULL) {
        if(xwin->x->prompt_win == NULL ||
                xwin->x->prompt_win == xwin) //has prompt win, can't response
            xwin->on_event(xwin, ev);
    }
}

uint32_t x_get_display_id(int32_t index_def) {
    int32_t disp_index = index_def;
    if(index_def < 0) {
        const char* disp = getenv("DISPLAY_ID");
        if(disp != NULL && disp[0] != '\0')
            disp_index = atoi(disp);
    }
    if(disp_index < 0 || disp_index >= x_get_display_num())
        disp_index = 0;
    return disp_index;
}

int x_screen_info(xscreen_info_t* scr, int32_t disp_index) {
    disp_index = x_get_display_id(disp_index);
    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->addi(&in, disp_index);

    int ret = dev_cntl("/dev/x", X_DCNTL_GET_INFO, &in, &out);
    if(ret == 0)
        proto_read_to(&out, scr, sizeof(xscreen_info_t));

    PF->clear(&in);
    PF->clear(&out);
    return ret;
}

typedef struct {
    xscreen_info_t screen;
    graph_t g;
} xscreen_t;

#define SCREEN_MAX 8
static xscreen_t _x_screens[SCREEN_MAX];

int x_fetch_screen_graph(uint32_t index, graph_t* g) {
    xscreen_info_t scrinfo;
    if(g == NULL || index >= SCREEN_MAX)
        return -1;
    if(x_screen_info(&scrinfo, index) != 0)
        return -1;
    if(scrinfo.g_shm_id == -1)
        return -1;

    xscreen_t* xscr = &_x_screens[index];
    uint32_t* buffer = xscr->g.buffer;
    if(buffer == NULL) {
        buffer = (uint32_t*)shmat(scrinfo.g_shm_id, 0, 0);
        if(buffer == (void*)-1)
            return -1;

        xscr->g.buffer = buffer;
        xscr->g.w = scrinfo.size.w;
        xscr->g.h = scrinfo.size.h;
        xscr->g.need_free = false;
    }

    memcpy(g, &xscr->g, sizeof(graph_t));
    return 0;
}

int x_get_display_num(void) {
    proto_t out;
    PF->init(&out);

    int ret = 0;
    if(dev_cntl("/dev/x", X_DCNTL_GET_DISP_NUM, NULL, &out) == 0)
        ret = proto_read_int(&out);
    PF->clear(&out);
    return ret;
}

/*
static void sig_stop(int sig_no, void* p) {
    (void)sig_no;
    x_t* x = (x_t*)p;
    x->terminated = true;
}
*/

void x_terminate(x_t* x) {
    if(x == NULL)
        return;
    x->terminated = true;
    if(x->evt_node != 0) {
        vfs_wakeup(x->evt_node, VFS_EVT_RD);
    }
}

const char* x_get_own_dir(char* ret, uint32_t len) {
    return cmain_get_own_dir(ret, len);
}

static x_theme_t _x_theme;

static int x_update_theme(void) {
    int xserv_pid = dev_get_pid("/dev/x");
    if(xserv_pid < 0)
        return -1;

    proto_t out;
    PF->init(&out);
    if(dev_cntl_by_pid(xserv_pid, X_DCNTL_GET_THEME, NULL, &out) != 0) {
        slog("update theme error\n");
        PF->clear(&out);
        return -1;
    }	

    proto_read_to(&out, &_x_theme, sizeof(x_theme_t));
    PF->clear(&out);
    x_set_hidpi(_x_theme.hidpi, _x_theme.hidpi_scale);
    return 0;
}

int x_get_theme(x_theme_t* theme) {
    if(theme == NULL)
        return -1;
    if(x_update_theme())
        return -1;
    memcpy(theme, &_x_theme, sizeof(x_theme_t));
    return 0;
}

/*the xwm decoration theme (titleH/frameW/shadow, already HiDPI-scaled by
  the server's theme loader). Clients placing themselves against a screen
  edge need it to reserve the frame ring and shadow band getWinSpace wraps
  around the workspace, so the decoration is not clipped off-screen.*/
int x_get_xwm_theme(xwm_theme_t* theme) {
    if(theme == NULL)
        return -1;
    int xserv_pid = dev_get_pid("/dev/x");
    if(xserv_pid < 0)
        return -1;

    proto_t out;
    PF->init(&out);
    if(dev_cntl_by_pid(xserv_pid, X_DCNTL_GET_XWM_THEME, NULL, &out) != 0) {
        PF->clear(&out);
        return -1;
    }
    proto_read_to(&out, theme, sizeof(xwm_theme_t));
    PF->clear(&out);
    return 0;
}

void  x_init(x_t* x, void* data) {
    memset(&_x_theme, 0, sizeof(x_theme_t));
    x_set_hidpi(false, 1.0);
    x_get_theme(&_x_theme);

    memset(_x_screens, 0, sizeof(xscreen_info_t)*SCREEN_MAX);
    memset(x, 0, sizeof(x_t));
    x->data = data;
    x->evt_node = 0;
    vfs_get_by_name("/dev/x", &x->dev_fsinfo);
    //sys_signal(SYS_SIG_STOP, sig_stop, x);
}

int x_get_desktop_space(int disp_index, grect_t* r) {
    disp_index = x_get_display_id(disp_index);
    int res = -1;
    proto_t out, in;
    PF->init(&in)->addi(&in, disp_index);
    PF->init(&out);

    if(dev_cntl("/dev/x", X_DCNTL_GET_DESKTOP_SPACE, &in, &out) == 0) {
        if(proto_read_int(&out) == 0) {
            proto_read_to(&out, r, sizeof(grect_t));
            res = 0;
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return res;
}

/*The desktop is not a buffer of its own: xserverd draws it straight into the
  display scan-out graph (display->g) and hands that same shm id to xwm via
  XWM_CNTL_DRAW_DESKTOP, which xwm maps in fetch_desktop_graph(). A client can
  only reach that segment through X_DCNTL_GET_INFO's g_shm_id - the very id
  x_fetch_screen_graph() already attaches to and caches in _x_screens - so we
  resolve disp_index (-1 means the current display, as the other desktop APIs
  do) and reuse that cached mapping instead of shmat'ing the same segment a
  second time.*/
int x_fetch_desktop_graph(int disp_index, graph_t* g) {
    disp_index = x_get_display_id(disp_index);
    return x_fetch_screen_graph((uint32_t)disp_index, g);
}

int x_set_desktop_space(int disp_index, const grect_t* r) {
    int res = -1;
    proto_t out, in;
    PF->format(&in, "i,m", disp_index, r, sizeof(grect_t));
    PF->init(&out);

    if(dev_cntl("/dev/x", X_DCNTL_SET_DESKTOP_SPACE, &in, &out) == 0) {
        res = proto_read_int(&out);
    }
    PF->clear(&in);
    PF->clear(&out);
    return res;
}

int x_set_top_app(const char* fname) {
    int res = -1;
    proto_t in, out;
    PF->init(&in)->adds(&in, fname);

    PF->init(&out);
    if(dev_cntl("/dev/x", X_DCNTL_SET_TOP, &in, &out) == 0)
        res = proto_read_int(&out);
    PF->clear(&in);
    PF->clear(&out);
    return res;
}

int  x_show_cursor(bool show) {
    proto_t in;
    PF->init(&in)->addi(&in, (int32_t)show);

    int res = dev_cntl("/dev/x", X_DCNTL_SHOW_CURSOR, &in, NULL);
    PF->clear(&in);
    return res;
}

int x_set_app_name(x_t* x, const char* fname) {
    if(fname == NULL || fname[0] == 0 ||
            x == NULL || x->main_win == NULL || x->main_win->xinfo == NULL)
        return -1;

    memset(x->main_win->xinfo->name, 0, X_APP_NAME_MAX);
    strncpy(x->main_win->xinfo->name, fname, X_APP_NAME_MAX-1);
    return 0;
}

int x_exec(const char* fname) {
    if(x_set_top_app(fname) == 0)
        return 0;

    int pid = fork();
    if(pid == 0) {
        proc_detach();
        setenv("X_APP_NAME", fname);
        proc_exec(fname); 
    }
    return 0;
}

const char* x_get_theme_fname(const char* prefix,
        const char* app_name,
        const char* fname, 
        char* ret,
        uint32_t len) {
    memset(ret, 0, len);
    if(fname[0] == '/') {
        strncpy(ret, fname, 255);
        return ret;
    }

    x_theme_t theme;
    x_get_theme(&theme);

    if(app_name == NULL || app_name[0] == 0)
        snprintf(ret, 255, "%s/%s/%s", prefix, theme.name, fname);
    else
        snprintf(ret, 255, "%s/%s/%s/%s", prefix, theme.name, app_name, fname);
    return ret;
}

const char* x_get_res_name(const char* name, char* ret, uint32_t len) {
    memset(ret, 0, len);
    if(name == NULL || name[0] == 0)
        return ret;
    
    if(name[0] == '/') {
        strncpy(ret, name, len);
        return ret;
    }

    char wkdir[FS_FULL_NAME_MAX+1] = {0};
    x_get_own_dir(wkdir, FS_FULL_NAME_MAX);
    if(wkdir[1] == 0 && wkdir[0] == '/')
        snprintf(ret, len, "/res/%s", name);
    else
        snprintf(ret, len, "%s/res/%s", wkdir, name);
    return ret;
}

/*idle poll period while a skipped fps_async present is owed: a fraction of
  the server frame, so the retry lands right after the buffer is handed back.
  A server that does not hand it back for a while (asleep, display busy) is
  polled at the slow period instead, so an owed frame never turns into a
  spinning client.*/
#define X_PRESENT_RETRY_USEC      2000
#define X_PRESENT_RETRY_SLOW_USEC 50000
#define X_PRESENT_RETRY_FAST_MAX  32

int  x_run(x_t* x, void* loop_data) {
    int xserv_pid = dev_get_pid("/dev/x");
    if(xserv_pid < 0) {
        return -1;
    }

    while(true) {
        if(x->main_win != NULL && x->main_win->xinfo != NULL)
            break;
        usleep(100000);
    }

    x_set_app_name(x, getenv("X_APP_NAME"));

    bool block = x->on_loop==NULL ? true:false;
    uint32_t owed_polls = 0;
    xevent_t xev;
    while(!x->terminated) {
        /*fps_async: publish presents that had to be skipped because the server
          was still compositing the handoff buffer. The picture only exists in
          ws_g and the widget layer has already consumed its dirty state, so
          this is the only thing that will ever put it on screen.*/
        xwin_retry_pending_presents();
        /*A present that is still owed after the retry must not be left to the
          next event: parking on the event node with no timeout would hold the
          newest frame back until some later event arrives - and the frame
          painted for that event then finds the handoff buffer just taken by
          this late retry and is skipped in turn, so the window runs one frame
          behind for good and its final frame (a released touch contact, the
          last key of a line) never reaches the screen at all. The server's
          X_NOT_READY_TIMEOUT_MS re-request only covers a window that never
          became ready. So poll instead of parking while a present is owed;
          the server hands the buffer back within one of its frames.*/
        bool owed = xwin_present_pending();
        if(!owed)
            owed_polls = 0;

        int res = -1;
        /*x_poll_event() + xwin_dispatch_event() are the two halves of this body,
          published so a foreign event loop can drive them itself.  x_run() goes
          through the same two calls rather than keeping a private copy, so the
          routing cannot drift between the two entry points.  The one difference
          is the pid: resolved once here instead of via the file-static cache,
          because x_run() needs it before the loop to bail out early when there
          is no server at all.*/
        if(x_pop_event(x, &xev)) {
            res = 0;
        }
        else {
            res = x_get_event(x, xserv_pid, &xev, block && !owed);
            if(res != 0 && block && owed) {
                if(owed_polls < X_PRESENT_RETRY_FAST_MAX) {
                    owed_polls++;
                    usleep(X_PRESENT_RETRY_USEC);
                }
                else {
                    usleep(X_PRESENT_RETRY_SLOW_USEC);
                }
            }
        }
        if(res == 0) {
            xwin_dispatch_event(x, &xev);
        }
        else if(x->on_loop != NULL) {
            x->on_loop(loop_data);
        }
    }
    dev_cntl_by_pid(xserv_pid, X_DCNTL_QUIT, NULL, NULL);
    return 0;
}

#ifdef __cplusplus
}
#endif
