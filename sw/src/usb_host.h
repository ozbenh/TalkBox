#ifndef __USB_HOST_H
#define __USB_HOST_H

/*
 * The USB host ports, for keyboards and mice (TALKBOX_USB_HOST_PIO): TinyUSB on
 * Pico-PIO-USB, J9 on USB_DP and USB_DM, J14 on USB2_DP and USB2_DM (hw_rev_map.h),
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
