#include <ewoksys/proc.h>
#include <stdio.h>

int main(void) {
    /* Keep the application identity in argv[0] for the Dock and xserverd. */
    proc_exec_with_cmdline("/apps/nsh/nsh", "/apps/xprocs/xprocs /apps/xprocs/res/App.tsx");
    fprintf(stderr, "xprocs: cannot start Native Shell, trying classic UI\n");
    proc_exec("/apps/xprocs/xprocs-classic");
    return 1;
}
