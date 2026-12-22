#include <ewoksys/proc.h>
#include <stdio.h>

int main(void) {
    /* Retain the Activity Monitor identity for the Dock and xserverd. */
    proc_exec_with_cmdline("/apps/nsh/nsh", "/apps/activity/activity /apps/activity/res/App.tsx");
    fprintf(stderr, "activity: cannot start Native Shell\n");
    return 1;
}
