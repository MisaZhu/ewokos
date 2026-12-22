#include <ewoksys/proc.h>
#include <stdio.h>

int main(void) {
    /* Retain the System Settings identity for the Dock and xserverd. */
    proc_exec_with_cmdline("/apps/nsh/nsh", "/apps/settings/settings /apps/settings/res/App.tsx");
    fprintf(stderr, "settings: cannot start Native Shell\n");
    return 1;
}
