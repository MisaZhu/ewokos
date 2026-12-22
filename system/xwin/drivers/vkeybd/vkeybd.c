#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>
#include <ewoksys/ipc.h>
#include <ewoksys/proc.h>
#include <ewoksys/core.h>
#include <ewoksys/proto.h>
#include <ewoksys/keydef.h>
#include <ewoksys/kernel_tic.h>
#include <x/xcntl.h>

static int  _keyb_fd = -1;
static uint32_t _fps = 60;

#define KEY_NUM 4
static uint8_t _keys[KEY_NUM];
static int32_t _rd = 0;
static bool _release = false;
// Ordered sources retain transitions upstream. Do not overwrite an unread
// transition (including the last key-up) before xim consumes it.
static bool _ordered, _unread;

static bool physical;
static uint8_t codes[KEY_NUM];
static int paired_pid = -1, paired_fd = -1;
static int end_pairs(vdevice_t* dev, int fd, int pid, ewokos_addr_t node,
                     fsinfo_t* info, void* data) {
    (void)dev; (void)node; (void)info; (void)data;
    if(paired_fd == fd && paired_pid == pid) paired_pid = paired_fd = -1;
    return 0;
}

static int enable_pairs(vdevice_t* dev, int fd, int pid, fsinfo_t* info, int cmd,
                        proto_t* in, proto_t* out, void* data) {
    (void)dev; (void)info; (void)in; (void)out; (void)data;
    if(cmd != KEYB_FCNTL_EVDEV || !physical) return -1;
    if(paired_pid >= 0 && (paired_pid != pid || paired_fd != fd)) return -1;
    paired_pid = pid;
    paired_fd = fd;
    return 0;
}

static int vkeyb_read(vdevice_t* dev, int fd,
        int from_pid,
        fsinfo_t* info,
        void* buf,
        int size,
        off_t offset,
        void* p) {

    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)info;
    (void)offset;
    (void)p;

    if(_keyb_fd < 0)
        return -1;

    _unread = false;
    /* Keep returning the current held-key snapshot until loop_step()
       observes a change. keyb.c relies on stable held-state reads to
       derive HOLD/REPEAT without synthesizing spurious releases when the
       reader polls between two vkeybd refreshes. */
    if(_rd > 0) {
        if(fd == paired_fd && from_pid == paired_pid) {
            int n = _rd < size/2 ? _rd : size/2;
            for(int i=0; i<n; i++) {
                ((uint8_t*)buf)[2*i] = _keys[i];
                ((uint8_t*)buf)[2*i+1] = codes[i];
            }
            return 2*n;
        }
        int ret = _rd;
        if(ret > size)
            ret = size;
        memcpy(buf, _keys, ret);
        return ret;
    }
    else {
        if(!_release)
            //return 0;
            return VFS_ERR_RETRY;
        else
            _release = false;
    }
    return 0;
}

static int x_show_cursor(bool show) {
    proto_t in;
    PF->init(&in)->addi(&in, (int32_t)show);

    int res = dev_cntl("/dev/x", X_DCNTL_SHOW_CURSOR, &in, NULL);
    PF->clear(&in);
    return res;
}

static int x_next_focus(void) {
    int res = dev_cntl("/dev/x", X_DCNTL_NEXT_FOCUS, NULL, NULL);
    return res;
}

static int x_launcher(void) {
    int res = dev_cntl("/dev/x", X_DCNTL_LAUNCHER, NULL, NULL);
    return res;
}

static int x_close_focus(void) {
    int res = dev_cntl("/dev/x", X_DCNTL_CLOSE_FOCUS, NULL, NULL);
    return res;
}

/*
 * Window-manager side effects (dev_cntl round-trips into xserverd) must NOT be
 * fired from inside vkeyb_loop()'s ipc_disable() window. This is the exact
 * hazard vjoystickd was hardened against: while /dev/vkeyb is disabled every
 * client that issues an IPC gets IPC_ERROR_RETRY and parks until ipc_enable(),
 * and dev_cntl("/dev/x") is a synchronous round-trip whose latency is bounded
 * only by xserverd -- so holding the disable window across it makes the whole
 * keyboard/joystick chain (vkeybd -> vjoystickd -> xmouse/xim) deaf for that
 * full latency, indefinitely if xserverd is itself busy (e.g. during startup).
 * The loop therefore only CLASSIFIES the chord here and defers the actual call.
 */
enum {
    XACT_NONE = 0,
    XACT_NEXT_FOCUS,
    XACT_LAUNCHER,
    XACT_CLOSE_FOCUS
};

static void x_action_fire(int act) {
    switch(act) {
    case XACT_NEXT_FOCUS:  x_next_focus();  break;
    case XACT_LAUNCHER:    x_launcher();    break;
    case XACT_CLOSE_FOCUS: x_close_focus(); break;
    default: break;
    }
}

static int ctrl_down(uint8_t* keys, uint8_t num) {
    for(int i=0; i<num; i++) {
        if(keys[i] == KEY_CTRL)
            return i;
    }
    return -1;
}

static bool do_keyb_spec(uint8_t* keys, uint8_t num, int* act) {
    int i = ctrl_down(keys, num);
    for(int j=0; j<num; j++) {
        uint8_t c = keys[j];
        if(i >= 0) {
            if(c == KEY_TAB) { //tab for focus
                *act = XACT_NEXT_FOCUS;
                return true;
            }
            else if(c == 'h') { //h for launcher 
                *act = XACT_LAUNCHER;
                return true;
            }
            else if(c == 'e') { //e for close
                *act = XACT_CLOSE_FOCUS;
                return true;
            }
        }
        else if(c == JOYSTICK_L1) {
            *act = XACT_LAUNCHER;
            return true;
        }
        else if(c == KEY_END || c == KEY_HOME) {
            *act = XACT_CLOSE_FOCUS;
            return true;
        }
    }
    return false;
}

/* Only the window-manager chords (Ctrl+Tab / Ctrl+H / Ctrl+E, the combos
   do_keyb_spec() fires on release) are reserved. Every other Ctrl combo must
   reach the focused app, exactly like Shift+key does, so xim can cook it via
   keyb_ctrl_value() (Ctrl+C, Ctrl+P, Ctrl+U, ...). */
static bool wm_combo_down(uint8_t* keys, uint8_t num) {
    if(ctrl_down(keys, num) < 0)
        return false;
    for(int i=0; i<num; i++) {
        uint8_t c = keys[i];
        if(c == KEY_TAB || c == 'h' || c == 'e')
            return true;
    }
    return false;
}

static int sel_down(uint8_t* keys, uint8_t num) {
    for(int i=0; i<num; i++) {
        if(keys[i] == JOYSTICK_SELECT)
            return i;
    }
    return -1;
}

static uint32_t vkeyb_check_poll_events(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)info;
    (void)p;

    return (_rd > 0 || _release) ? VFS_EVT_RD : 0;
}

static bool do_joys_spec(uint8_t* keys, uint8_t num, uint8_t* ret_key, int* act) {
    int i = sel_down(keys, num);
    for(int j=0; j<num; j++) {
        uint8_t c = keys[j];
        if(i >= 0) {
            if(j == i)
                continue;
            if(c == JOYSTICK_A) { //A for next ux
                *ret_key = JOYSTICK_START;
                return true;
            }
            else if(c == JOYSTICK_X) { //X for next focus
                *act = XACT_NEXT_FOCUS;
                return true;
            }
            else if(c == JOYSTICK_B) { 
                *ret_key = JOYSTICK_R1;
                return true;
            }
            else if(c == KEY_HOME || c == JOYSTICK_START) { 
                *act = XACT_CLOSE_FOCUS;
                return true;
            }
        }
        else if(c == KEY_HOME) {
            //x_launcher();
            *act = XACT_CLOSE_FOCUS;
            return true;
        }
        else if(c == KEY_END) {
            *act = XACT_CLOSE_FOCUS;
            return true;
        }
    }
    return false;
}

static uint8_t _keyb_type = 'k';

static uint32_t ct = 0;
static int vkeyb_loop(vdevice_t* dev, void* p){
    (void)p;
    uint64_t tik = kernel_tic_ms(0);
    uint32_t tm = 1000/_fps;
    uint8_t keys[KEY_NUM] = {0};

    /*
     * Deferred side effects, mirroring vjoystickd. Neither the xserverd chord
     * action nor vfs_wakeup() (a synchronous round-trip into vfsd) may run
     * inside the ipc_disable() window below: doing so holds /dev/vkeyb deaf for
     * the full peer latency and stalls the vkeybd -> vjoystickd -> xmouse/xim
     * chain. Both are recorded here and fired AFTER ipc_enable(). read(_keyb_fd)
     * stays inside the window: _keyb_fd is O_NONBLOCK, so _read() breaks out on
     * EAGAIN instead of parking, and it never touches a peer server.
     */
    int  deferred_act = XACT_NONE;
    bool do_wakeup = false;

    ipc_disable();

    if (_ordered && _unread) {
        ipc_enable();
        usleep(1000);
        return 0;
    }
    if (_ordered)
        _release = false;
    int32_t rd;
    if(physical) {
        uint8_t pairs[2*KEY_NUM];
        rd = read(_keyb_fd, pairs, sizeof(pairs));
        if(rd > 0) rd /= 2;
        for(int i=0; i<rd; i++) {
            keys[i] = pairs[2*i];
            codes[i] = pairs[2*i+1];
        }
    } else rd = read(_keyb_fd, keys, KEY_NUM);
    for(int i=0; i<KEY_NUM; i++) {
        uint32_t c = _keys[i];
        if(c == 0)
            continue;

        _release = true;
        for(int j=0; j<rd; j++) {
            if(c == keys[j]) {
                _release = false;
                break;
            }
        }

        if(_release)
            break;
    }

    if(_release) {
        if(_keyb_type == 'k') {
            if(do_keyb_spec(_keys, KEY_NUM, &deferred_act)) {
                rd = 0;
            }
        }
        else if(_keyb_type == 'j') {
            uint8_t ret_key = 0;
            if(do_joys_spec(_keys, KEY_NUM, &ret_key, &deferred_act)) {
                rd = 0;
                if(ret_key > 0) {
                    rd = 1;
                    keys[0] = ret_key;
                }
            }
        }
    }

    memset(_keys, 0, KEY_NUM);
    if(rd > 0) {
        memcpy(_keys, keys, rd);
        if(_keyb_type == 'k') {
            if(wm_combo_down(_keys, KEY_NUM))
                rd = 0;
        }
        else if(_keyb_type == 'j') {
            if(sel_down(_keys, KEY_NUM) >= 0) {
                rd = 0;
            }
        }
    }
    _rd = rd;

    if(_rd > 0 || _release) {
        _unread = _ordered;
        do_wakeup = true;
    }
    ipc_enable();

    /* Fire the peer round-trips only now that IPC is re-enabled. The chord
       action preserves its original ordering ahead of the reader wakeup. */
    if(deferred_act != XACT_NONE)
        x_action_fire(deferred_act);
    if(do_wakeup)
        vfs_wakeup(dev->mnt_info.node, VFS_EVT_RD);

    uint32_t gap = (uint32_t)(kernel_tic_ms(0) - tik);
    if(gap < tm) {
        gap = tm - gap;
        usleep(gap*1000);
    }
    return 0;
}

static int doargs(int argc, char* argv[]) {
    int c = 0;
    while (c != -1) {
        c = getopt (argc, argv, "qf:t:");
        if(c == -1)
            break;

        switch (c) {
        case 'q':
            _ordered = true;
            break;
        case 'f':
            _fps = atoi(optarg);
            break;
        case 't':
            _keyb_type = optarg[0];
            break;
        default:
            c = -1;
            break;
        }
    }
    return optind;
}

int main(int argc, char** argv) {
    _fps = 60;
    _keyb_type = 'k';
    int32_t argind =  doargs(argc, argv);
    const char* mnt_point = "/dev/vkeyb";
    const char* keyb_dev = "/dev/keyb0";
    if(argind < argc) {
        mnt_point = argv[argind];
        argind++;
    }

    if(argind < argc) {
        keyb_dev = argv[argind];
    }

    _keyb_fd = open(keyb_dev, O_RDONLY | O_NONBLOCK);
    if(_keyb_fd < 0) {
        return -1;
    }

    if(_ordered && _keyb_type == 'k')
        physical = vfs_fcntl_wait(_keyb_fd, KEYB_FCNTL_EVDEV, NULL) == 0;

    vdevice_t dev;
    memset(&dev, 0, sizeof(vdevice_t));
    strcpy(dev.desc, "vkeybtick");
    dev.close = end_pairs;
    dev.fcntl = enable_pairs;
    dev.read = vkeyb_read;
    dev.loop_step = vkeyb_loop;
    dev.check_poll_events = vkeyb_check_poll_events;

    device_run(&dev, mnt_point, FS_TYPE_CHAR, 0444, false);

    close(_keyb_fd);
    return 0;
}
