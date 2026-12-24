/* Only installed by test_palette.py, after wlsession drops privileges. */
#include <ewoksys/proc.h>
#include <unistd.h>

int main(void) {
    if(getuid()<=1) return 1;
    int child=fork();
    if(child<0) return 1;
    if(child) return proc_exec("/apps/ewwayd/ewwayd-real native");
    proc_detach();
    sleep(3);
    return proc_exec("/bin/palette --test-reopen");
}
