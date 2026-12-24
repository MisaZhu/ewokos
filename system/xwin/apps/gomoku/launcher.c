#include <ewoksys/proc.h>
#include <stdio.h>

int main(void) {
    /* Retain the Gomoku identity for the Dock and xserverd. */
    proc_exec_with_cmdline("/apps/nsh/nsh", "/apps/gomoku/gomoku /apps/gomoku/res/App.tsx");
    fprintf(stderr, "gomoku: cannot start Native Shell\n");
    return 1;
}
