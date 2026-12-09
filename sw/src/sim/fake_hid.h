#ifndef __FAKE_HID_H
#define __FAKE_HID_H

/*
 * A fake keyboard or mouse of the simulator's Bluetooth or USB, in the HID manager
 * (hid_manager.h). It sends nothing: the window's keyboard and mouse go through their own
 * device (sim_adb.cpp). A keyboard prints the LEDs it gets.
 */

#include "hid_device.h"

class FakeHidDevice : public HidDevice {
public:
	FakeHidDevice(BusType bus) : HidDevice(bus), name("") { }

	/* Get the LEDs set with HidManager::set_leds(), as a boot keyboard. Its bus calls this
	 * from its poller.
	 */
	void		update();

	const char *	name;

protected:
	virtual bool	send_leds(uint8_t report_id, uint8_t leds) override;
};

#endif /* __FAKE_HID_H */
