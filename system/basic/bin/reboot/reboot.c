#include <stdio.h>
#include <ewoksys/syscall.h>

/* SYS_PLATFORM_CTL op 1 is the kernel's generic PSCI SYSTEM_RESET ABI
 * (same value on every machine); no machine header is consulted here. */
#define MACHINE_PLATFORM_RESET 1u

/* Reset the board via PSCI SYSTEM_RESET (TF-A BL31).  Requires root
 * (SYS_PLATFORM_CTL is CAP_ROOT-gated).  Used by the automation pipeline to
 * reboot the board between test iterations without a manual power-cycle. */
int main(int argc, char* argv[]) {
    (void)argc; (void)argv;
    printf("reboot: PSCI SYSTEM_RESET\n");
    syscall3(SYS_PLATFORM_CTL, MACHINE_PLATFORM_RESET, 0, 0);
    printf("reboot: reset did not take effect (need root?)\n");
    return 1;
}