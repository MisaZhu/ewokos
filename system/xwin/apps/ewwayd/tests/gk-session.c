/* QEMU-only launcher run by wlsession after dropping privileges. */
#include <ewoksys/proc.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/wait.h>
int main(void) {
    if(fork()!=0) return proc_exec("/home/misa/wlnative/ewwayd gk-native");
    proc_detach();
    int fd=open("/dev/tty0",O_WRONLY);
    if(fd>=0) dup2(fd,1);
    sleep(6);
    for(int i=0;i<40;i++) {
        if(i==2 && !fork()) return proc_exec("/home/misa/wlnative/waytest popup selection");
        int pid=fork();
        if(!pid) return proc_exec("/home/misa/wlnative/ewwayd capture");
        if(pid>0) waitpid(pid, NULL, 0);
        sleep(1);
    }
    return 0;
}
