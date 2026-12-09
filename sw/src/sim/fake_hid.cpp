/*
 * A fake keyboard or mouse of the simulator's Bluetooth or USB (fake_hid.h)
 */
#include <cstdio>

#include "fake_hid.h"
#include "hid_manager.h"
#include "log_subsystems.h"

/* A boot keyboard's report descriptor, as far as the LEDs go: an output report without an
 * ID, Num Lock, Caps Lock and Scroll Lock in bits 0 to 2
 */
static const uint8_t s_desc[] = {
	0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x03, 0x75, 0x01,
	0x95, 0x03, 0x91, 0x02, 0xc0,
};

void FakeHidDevice::update()
{
	update_leds(s_desc, sizeof(s_desc));
}

bool FakeHidDevice::send_leds(uint8_t, uint8_t leds)
{
	tlog_debug(bus() == BUS_BT ? LogSub_Bt : LogSub_Usb, "%s: LEDs%s%s%s%s", name,
		   leds & HidManager::LED_NUM ? " Num" : "",
		   leds & HidManager::LED_CAPS ? " Caps" : "",
		   leds & HidManager::LED_SCROLL ? " Scroll" : "", leds ? "" : " off");
	return true;
}
