/* Test-only GNU ld --wrap=display_flush. Inject a failure on the first
 * two-rectangle submission regardless of boot/title frame coalescing. */
#include <display/display.h>
int __real_display_flush(display_t *display,bool waiting);
int __wrap_display_flush(display_t *display,bool waiting) {
    static int failed;
    display_ctrl_t *ctrl=display_ctrl(display);
    if(!failed && ctrl && ctrl->dirty_num==2) {
        failed=1;
        return -1;
    }
    return __real_display_flush(display,waiting);
}
