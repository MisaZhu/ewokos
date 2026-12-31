#ifndef EWOKSYS_USBNET_H
#define EWOKSYS_USBNET_H

/*
 * Shared protocol between the USB host driver (usbhostd, which may claim
 * a CDC Ethernet (ECM) USB network interface -- e.g. the QEMU usb-net
 * device on the raspi machines) and a board net driver that re-publishes
 * the link as a plain /dev/eth0 character node for netd's ether_tap.
 * The frames travel over FS_CMD_DEV_CNTL/dev_cntl on the host driver's
 * device node (e.g. /dev/hid0), same transport as USBHCI_CMD_*.
 *
 * Command numbers live in their own range, disjoint from USBMSC_CMD_*
 * (10-15), USBFS/SDFSD (21-25), USBHCI_CMD_* (30-35), USB_UVC_CMD_*
 * (40-43) and MTP_CMD_* (50+).
 */

/* out: attached (int 0/1), mac (6 bytes), mtu (int); mac is zero while
 * no interface is claimed */
#define USBNET_CMD_INFO   60
/* out: pending_rx (int), tx_ready (int 0/1); also drains the controller
 * into the bsp RX queue so a poll keeps the flow moving */
#define USBNET_CMD_POLL   61
/* out: one Ethernet frame (no length prefix, FCS stripped); an empty
 * blob means no frame is pending */
#define USBNET_CMD_RX     62
/* in: one Ethernet frame (no length prefix, no FCS); out: none
 * (status only) */
#define USBNET_CMD_TX     63

#endif