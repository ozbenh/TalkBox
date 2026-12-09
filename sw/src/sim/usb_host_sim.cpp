/*
 * USB in the simulator: a fake keyboard and a fake mouse, unplugged at start, plugged in
 * and unplugged from TalkBox's console (init.h). Like the real ports, they take their HID
 * devices from a pool in the manager.
 */
#include <cstdio>

#include "tdl_poll.h"

#include "init.h"
#include "hid_manager.h"
#include "fake_hid.h"
#include "log_subsystems.h"

#define USB_HID_DEVICES		4

struct FakeUsb {
	const char *	name;
	uint8_t		roles;
	FakeHidDevice *	hid;		/* plugged in: its device */
};

static FakeUsb s_fakes[] = {
	{ "USB Keyboard", HidDevice::ROLE_KEYBOARD, nullptr },
	{ "USB Mouse", HidDevice::ROLE_MOUSE, nullptr },
};

#define FAKE_COUNT	(sizeof(s_fakes) / sizeof(s_fakes[0]))

/* The keyboards' LEDs */
class FakeUsbPoller : public Tdl::Poller {
protected:
	void poll()
	{
		for (HidDevice *d = HidManager::next(HidDevice::BUS_USB); d;
		     d = HidManager::next(HidDevice::BUS_USB, d))
			static_cast<FakeHidDevice *>(d)->update();
	}
};

void sim_usb_host(void)
{
	for (unsigned int i = 0; i < USB_HID_DEVICES; i++)
		HidManager::add_free(new FakeHidDevice(HidDevice::BUS_USB));
	(new FakeUsbPoller())->attach();
	printf("[sim] USB: K and M on TalkBox's console plug in and unplug a fake USB keyboard "
	       "and mouse.\n");
}

void sim_usb_plug(unsigned int i)
{
	FakeUsb *f;

	if (i >= FAKE_COUNT)
		return;
	f = &s_fakes[i];
	if (f->hid) {
		HidManager::release(f->hid);
		f->hid = nullptr;
		tlog_info(LogSub_Usb, "%s: unplugged", f->name);
		return;
	}
	f->hid = static_cast<FakeHidDevice *>(HidManager::find_free(HidDevice::BUS_USB));
	if (!f->hid) {
		tlog_alert(LogSub_Usb, "%s: ignored, too many keyboards and mice", f->name);
		return;
	}
	f->hid->name = f->name;
	HidManager::claim(f->hid, f->roles);
	tlog_info(LogSub_Usb, "%s: plugged in", f->name);
}
