#ifndef BSP_INIT_H
#define BSP_INIT_H

#include <stdint.h>

/* Generic boot-source classes for the shared init's rootfs ordering. */
#define BSP_BOOT_SOURCE_UNKNOWN 0u
#define BSP_BOOT_SOURCE_SD      1u
#define BSP_BOOT_SOURCE_USB     2u
#define BSP_BOOT_SOURCE_NVME    3u
#define BSP_BOOT_SOURCE_NET     4u

/*
 * Per-machine boot contract consumed by the shared /sbin/init
 * (system/basic/sys/init).  The shared code carries no platform macros;
 * every platform decision below is answered by this machine's libbsp.
 */

/* Non-zero when the platform boots from a firmware boot initramfs that
 * init mounts through "sdfsd -b" before selecting the persistent rootfs.
 * Zero selects the legacy direct-SD boot path. */
int bsp_init_has_bootfs(void);

/* Boot source reported by the firmware (BSP_BOOT_SOURCE_*); UNKNOWN on
 * platforms without a firmware boot-source hand-off. */
uint32_t bsp_init_boot_source(void);

/* Per-machine driver namespace under /drivers (the directory this
 * machine's drivers install into).  No leading or trailing slash. */
const char* bsp_init_driver_dir(void);

/* Non-zero when the PCIe owner daemon must run before the USB host's
 * first root-hub scan (platforms where PCIe bring-up power-cycles a
 * module shared with the USB bus). */
int bsp_init_early_pcie_owner(void);

/* Rescue-console serial daemon name under /drivers/<driver_dir>
 * (most machines ship uartd; virt uses ttyd). */
const char* bsp_init_serial_driver(void);

#endif