/* Private QEMU probe. Exercise the same raw slave as a full-screen app. */
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <ewoksys/klog.h>

int main(void) {
    for (int i=1;i<=50;i++) printf("Line %02d   history\n",i);
    printf("\033[H\033[2K\033[48;2;36;92;156mpt\033[0m"
           "\033[2;1H\033[2K\033[48;2;182;96;32mA中B\033[0m"
           "\033[3;1H\033[2K\033[1;36mEwokOS\033[0m   ANSI / VT\n"
           "\033[2KPress the up arrow to exit\n");
    fflush(stdout);
    klog("P26_VT ready\n");
    char buf[3];
    for(int i=0;i<3;i++) if(read(0,buf+i,1)!=1)return 1;
    if(memcmp(buf,"\033[A",3))return 2;
    klog("P26_VT arrow\n");
    return 0;
}
