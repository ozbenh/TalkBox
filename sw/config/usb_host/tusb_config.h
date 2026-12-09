#ifndef _TUSB_CONFIG_H
#define _TUSB_CONFIG_H

/*
 * TinyUSB configuration for TalkBox with TALKBOX_USB_HOST_PIO: the Pico's own
 * USB socket is the console (device, CDC, as pico_stdio_usb's own
 * configuration has it, which defines nothing once the host is linked),
 * and a host for keyboards and mice runs in PIO: J9 on GP14/GP15 (root port 1)
 * and J14 on GP17/GP16 (root port 2).
 */

#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS			OPT_OS_PICO
#endif

/* The console, on root port 0 */
#define CFG_TUSB_RHPORT0_MODE		OPT_MODE_DEVICE
#define CFG_TUD_ENABLED			1
#define CFG_TUD_CDC			1
#define CFG_TUD_CDC_RX_BUFSIZE		64
#ifndef CFG_TUD_CDC_TX_BUFSIZE		/* CMakeLists.txt gives the console's */
#define CFG_TUD_CDC_TX_BUFSIZE		64
#endif
#define CFG_TUD_CDC_EP_BUFSIZE		64
#define CFG_TUD_VENDOR			0

/* The host, in PIO */
#define CFG_TUH_ENABLED			1
#define CFG_TUH_RPI_PIO_USB		1
#define BOARD_TUH_RHPORT		1
#define CFG_TUH_ENUMERATION_BUFSIZE	256
#define CFG_TUH_HUB			1
#define CFG_TUH_DEVICE_MAX		4
/* A keyboard or a receiver dongle can have 3 or 4 HID interfaces */
#define CFG_TUH_HID			(3 * CFG_TUH_DEVICE_MAX)
#define CFG_TUH_HID_EP_BUFSIZE		64

#endif /* _TUSB_CONFIG_H */
