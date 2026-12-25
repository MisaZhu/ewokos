/* Launch inside the desktop PTY and send F5 then Ctrl+Up via QMP. */
#include <unistd.h>
#include <ewoksys/klog.h>

int main(void) {
    const unsigned char expected[]="\033[15~\033[1;5A";
    klog("FOOT_KEYS ready\n");
    for(unsigned i=0;i<sizeof(expected)-1;i++) {
        unsigned char c=0;
        if(read(0,&c,1)!=1 || expected[i]!=c) {
            klog("FOOT_KEYS mismatch at %d\n",(int)i);
            return 1;
        }
    }
    klog("FOOT_KEYS PASS\n");
    return 0;
}
