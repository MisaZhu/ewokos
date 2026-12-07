#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/proto.h>
#include <ewoksys/core.h>
#include <x/xcntl.h>
#include <x/xevent.h>
#include <x/xwin.h>
#include <ewoksys/vfs.h>
#include <mouse/mouse.h>


static void input(int pid, mouse_evt_t* mevt) {
    xevent_t ev;
    bool is_scroll = mevt->button == MOUSE_BUTTON_SCROLL_UP ||
            mevt->button == MOUSE_BUTTON_SCROLL_DOWN ||
            mevt->button == MOUSE_BUTTON_SCROLL_LEFT ||
            mevt->button == MOUSE_BUTTON_SCROLL_RIGHT;

    memset(&ev, 0, sizeof(xevent_t));
    ev.type = XEVT_MOUSE;
    ev.state = mevt->state;
    if(is_scroll) {
        /*
         * A wheel event belongs where the cursor already is: xserverd routes
         * it by the cursor position and keeps cpos untouched for a relative
         * event. Encoding it as an absolute position (this device's own last
         * point) teleports the cursor and misroutes the wheel as soon as two
         * pointers feed the server (USB mouse0 + Bluetooth mouse1 on qcom8gen3, or
         * a touch panel that moved the cursor away from the last mouse move).
         */
        ev.value.mouse.relative = 1;
        ev.value.mouse.rx = 0;
        ev.value.mouse.ry = 0;
    }
    else if(mevt->type == MOUSE_TYPE_REL){
        ev.value.mouse.relative = 1;
        ev.value.mouse.rx = mevt->x;
        ev.value.mouse.ry = mevt->y;
    }else if(mevt->type == MOUSE_TYPE_ABS){
        ev.value.mouse.relative = 0;
        ev.value.mouse.x = mevt->x;
        ev.value.mouse.y = mevt->y;
    }else{
        /* untyped button-only event: keep the cursor where it is,
         * a zeroed absolute event would teleport it to (0,0) */
        ev.value.mouse.relative = 1;
        ev.value.mouse.rx = 0;
        ev.value.mouse.ry = 0;
    }
    ev.value.mouse.button = mevt->button;
    proto_t in;
    PF->init(&in)->add(&in, &ev, sizeof(xevent_t));
    dev_cntl_by_pid(pid, X_DCNTL_INPUT, &in, NULL);
    PF->clear(&in);
}

/*travel from the press point that commits the drag immediately, without
  waiting out the 100ms hold: beyond click jitter, so a moving pointer
  drags right away while a stationary press keeps its jitter protection.
  Same distance-commit rule the touch path applies in xserverd
  (MT_DRAG_SLOP): drag clients (cards, sliders, splitters) act only on
  MOUSE_STATE_DRAG, so a pure time hold freezes the dragged object for
  the whole hold and swallows the start of a fast flick (measured on
  8gen3: first DRAG 101-107ms after press, 64-312px of travel ignored).*/
#define MOUSE_DRAG_SLOP 12

static int abs_16(int v) {
    return v < 0 ? -v : v;
}

int main(int argc, char** argv) {
    const char* dev_name = argc < 2 ? "/dev/mouse0":argv[1];
    int xpid = -1;
    int width = 0, height = 0;
    int click_detect = 0;

    uint64_t click_time = 0;
    uint64_t drag_time = 0;
    /*accumulated travel from the press point while the left button is
      held: REL events carry deltas, ABS events are diffed against the
      press position (already screen-scaled above)*/
    int drag_dx = 0, drag_dy = 0;
    int drag_px = 0, drag_py = 0;

    int fd = open(dev_name, O_RDONLY);
    if(fd < 0) {
        fprintf(stderr, "xmouse error: open [%s] failed!\n", dev_name);
        return -1;
    }

    while(xpid < 0) {
        xpid = dev_get_pid("/dev/x");
        if(xpid > 0) {
            xscreen_info_t scr;
            x_screen_info(&scr, 0);
            width = scr.size.w;
            height = scr.size.h;
            break;
        }	
        usleep(100000);
    }

    while(true) {
        mouse_evt_t mevt;
        if(mouse_read(fd, &mevt) == 1) {
            //calculate absolute position
            if(mevt.type == MOUSE_TYPE_ABS){
                mevt.x = mevt.x * width / 32768;
                mevt.y = mevt.y * height / 32768;
            }

            //double click detect
            if(mevt.state == MOUSE_STATE_UP && mevt.button == MOUSE_BUTTON_LEFT){
                if(kernel_tic_ms(0) - click_time < 300){
                    click_detect ++;
                }
                click_time = kernel_tic_ms(0);
                drag_time = 0;
            }

            //drag detect
            if(mevt.state == MOUSE_STATE_DOWN && mevt.button == MOUSE_BUTTON_LEFT ){
                drag_time = kernel_tic_ms(0);
                drag_dx = 0;
                drag_dy = 0;
                drag_px = mevt.x;
                drag_py = mevt.y;
            }

            if(mevt.state == MOUSE_STATE_MOVE){
                click_detect = 0;
                click_time = 0;
                if(drag_time != 0){
                    if(mevt.type == MOUSE_TYPE_ABS){
                        drag_dx = mevt.x - drag_px;
                        drag_dy = mevt.y - drag_py;
                    }
                    else {
                        drag_dx += mevt.x;
                        drag_dy += mevt.y;
                    }
                    /*commit on real travel OR the expired hold: a fast
                      drag must not lose its start to the time gate*/
                    if(kernel_tic_ms(0) - drag_time > 100 ||
                            abs_16(drag_dx) > MOUSE_DRAG_SLOP ||
                            abs_16(drag_dy) > MOUSE_DRAG_SLOP){
                        mevt.state = MOUSE_STATE_DRAG;
                    }
                }
            }

            //report original event
            input(xpid, &mevt);

            //report doubole click event
            /*if(click_detect > 0){
                click_detect = 0;
                click_time = 0;
                mevt.state = MOUSE_STATE_DOUBLE_CLICK;
                input(xpid, &mevt);
            }
            */
        }
        usleep(2000);
    }

    close(fd);
    return 0;
}
