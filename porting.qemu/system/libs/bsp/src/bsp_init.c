/* bsp_init.c: machine.virt (QEMU) boots straight from the SD card (no
   firmware boot initramfs hand-off) - stub implementation of the shared
   init's bsp_init contract.  bsp_init_has_bootfs() returns 0, so init
   takes the legacy direct-SD boot path. */
#include <bsp/bsp_init.h>

int bsp_init_has_bootfs(void) {
    return 0;
}

uint32_t bsp_init_boot_source(void) {
    return BSP_BOOT_SOURCE_UNKNOWN;
}

const char* bsp_init_driver_dir(void) {
    return "virt";
}

int bsp_init_early_pcie_owner(void) {
    return 0;
}

/* virt's rescue console is the ttyd daemon, not uartd. */
const char* bsp_init_serial_driver(void) {
    return "ttyd";
}