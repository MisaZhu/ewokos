/* Invoked by name from /bin/shell. fd 0/1 must both be the real slave. */
#include <unistd.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <stdio.h>
#include <ewoksys/klog.h>

int main(void) {
    struct winsize in={0},out={0};
    struct termios attrs;
    if(ioctl(0,TIOCGWINSZ,&in) || ioctl(1,TIOCGWINSZ,&out) ||
       !in.ws_row || !in.ws_col || in.ws_row!=out.ws_row || in.ws_col!=out.ws_col ||
       ioctl(0,TCGETS,&attrs) || ioctl(0,TCSETS,&attrs)) return 1;
    printf("Ready %u x %u\n",in.ws_col,in.ws_row);
    klog("PTY_PROBE rows=%d cols=%d\n",in.ws_row,in.ws_col);
    return 0;
}
