#ifndef __USB_HOST_H
#define __USB_HOST_H

/*
 * The USB host ports, for keyboards and mice (TALKBOX_USB_HOST_PIO): TinyUSB on
 * Pico-PIO-USB, J9 on GP14 (D+) and GP15 (D-), J14 on GP17 (D+) and GP16 (D-),
 * on core 0 (placement.h). Each HID interface that is a keyboard or a mouse
 * gets one of the USB HID devices (hid_manager.h), as each Bluetooth
 * connection does.
 */

#include "tdl_poll.h"

namespace UsbHost {

	/* The ports, their HID devices, and their task polled on loop. False if
	 * it couldn't start.
	 * Before Bt::init(): see main.cpp
	 */
	bool	init(Tdl::PollLoop *loop);

};

#endif /* __USB_HOST_H */
