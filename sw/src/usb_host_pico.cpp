/*
 * The USB host ports on the Pico (usb_host.h): TinyUSB's host on
 * Pico-PIO-USB, both ports in PIO block 2. TinyUSB calls the callbacks below from
 * tuh_task(), in the poll loop.
 */
#include <cstring>
#include <cstdio>

#include "pico/time.h"
#include "hardware/dma.h"
#include "pio_usb.h"
#include "tusb.h"

#include "usb_host.h"
#include "hw_rev_map.h"
#include "hid_manager.h"
#include "events.h"
#include "log_subsystems.h"

/* The PIO block, all of it. UsbHost::init() must run before Bluetooth
 * starts, or the CYW43 driver takes this block first (main.cpp)
 */
#define USB_PIO			2

/* The most HID interfaces that are keyboards or mice, of all the devices */
#define USB_HID_DEVICES		4

/* A HID interface of a device that is a keyboard or a mouse, with its report descriptor
 * (TinyUSB's is only there during tuh_hid_mount_cb())
 */
class UsbHidDevice : public HidDevice {
public:
	UsbHidDevice() : HidDevice(BUS_USB), dev_addr(0), idx(0), desc_len(0) { }

	uint8_t			dev_addr, idx;
	uint16_t		desc_len;
	uint8_t			desc[CFG_TUH_ENUMERATION_BUFSIZE];

protected:
	/* TinyUSB reads the report while it sends it, so keep it here. A report with an ID
	 * starts with it.
	 */
	virtual bool send_leds(uint8_t report_id, uint8_t leds) override
	{
		uint16_t len = 0;

		if (report_id)
			led_report[len++] = report_id;
		led_report[len++] = leds;
		return tuh_hid_set_report(dev_addr, idx, report_id, HID_REPORT_TYPE_OUTPUT,
					  led_report, len);
	}

private:
	uint8_t			led_report[2];
};

/* The manager has only UsbHidDevices on BUS_USB */
static UsbHidDevice *hid_find(uint8_t dev_addr, uint8_t idx)
{
	for (HidDevice *d = HidManager::next(HidDevice::BUS_USB); d;
	     d = HidManager::next(HidDevice::BUS_USB, d)) {
		UsbHidDevice *h = static_cast<UsbHidDevice *>(d);

		if (h->live() && h->dev_addr == dev_addr && h->idx == idx)
			return h;
	}
	return nullptr;
}

/* TinyUSB's host task, then the keyboards' LEDs */
class UsbPoller : public Tdl::Poller {
protected:
	void poll()
	{
		tuh_task();
		for (HidDevice *d = HidManager::next(HidDevice::BUS_USB); d;
		     d = HidManager::next(HidDevice::BUS_USB, d)) {
			UsbHidDevice *h = static_cast<UsbHidDevice *>(d);

			h->update_leds(h->desc, h->desc_len);
		}
	}
};

bool UsbHost::init(Tdl::PollLoop *loop)
{
	pio_usb_configuration_t cfg = PIO_USB_DEFAULT_CONFIG;

	/* J9's D- is the pin after D+ (PIO_USB_PINOUT_DPDM, the default) */
	cfg.pin_dp = HwRev::gpio(TB_GPIO_USB_DP);
	cfg.pio_tx_num = USB_PIO;
	cfg.pio_rx_num = USB_PIO;

	/* PIO-USB claims its DMA channel itself, and panics if it is taken */
	int ch = dma_claim_unused_channel(false);
	if (ch < 0) {
		tlog_alert(LogSub_Usb, "host: no DMA channel");
		return false;
	}
	dma_channel_unclaim(ch);
	cfg.tx_ch = ch;

	cfg.alarm_pool = alarm_pool_create_with_unused_hardware_alarm(1);
	if (!cfg.alarm_pool) {
		tlog_alert(LogSub_Usb, "host: no alarm");
		return false;
	}

	for (unsigned int i = 0; i < USB_HID_DEVICES; i++)
		HidManager::add_free(new UsbHidDevice());

	tuh_hid_set_default_protocol(HID_PROTOCOL_REPORT);
	tuh_configure(BOARD_TUH_RHPORT, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &cfg);
	if (!tuh_init(BOARD_TUH_RHPORT)) {
		tlog_alert(LogSub_Usb, "host: TinyUSB didn't start");
		return false;
	}
	/* J14, Pico-PIO-USB's second root port (TinyUSB's port 2), D- the
	 * pin before D+
	 */
	if (pio_usb_host_add_port(HwRev::gpio(TB_GPIO_USB2_DP), PIO_USB_PINOUT_DMDP) != 0)
		tlog_alert(LogSub_Usb, "host: J14 couldn't be added");

	UsbPoller *poller = new UsbPoller();
	poller->attach(loop);
	tlog_debug(LogSub_Usb, "host: J9 on GP%u/GP%u, J14 on GP%u/GP%u",
		   HwRev::gpio(TB_GPIO_USB_DP), HwRev::gpio(TB_GPIO_USB_DM),
		   HwRev::gpio(TB_GPIO_USB2_DP), HwRev::gpio(TB_GPIO_USB2_DM));
	return true;
}

/*
 * TinyUSB's callbacks
 */

void tuh_mount_cb(uint8_t dev_addr)
{
	uint16_t vid = 0, pid = 0;

	tuh_vid_pid_get(dev_addr, &vid, &pid);
	tlog_info(LogSub_Usb, "%u: %04x:%04x, %s speed, enumerated", dev_addr, vid, pid,
		  tuh_speed_get(dev_addr) == TUSB_SPEED_LOW ? "low" : "full");
}

void tuh_umount_cb(uint8_t dev_addr)
{
	tlog_info(LogSub_Usb, "%u: gone", dev_addr);
}

void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t idx, const uint8_t *desc, uint16_t desc_len)
{
	uint8_t roles = HidDevice::parse_descriptors(desc, desc_len);

	if (!roles) {
		tlog_info(LogSub_Usb, "%u.%u: HID, ignored: neither a keyboard nor a mouse",
			  dev_addr, idx);
		return;
	}

	if (desc_len > CFG_TUH_ENUMERATION_BUFSIZE) {
		tlog_info(LogSub_Usb, "%u.%u: HID, ignored: report descriptor of %u bytes",
			  dev_addr, idx, desc_len);
		return;
	}

	UsbHidDevice *h = static_cast<UsbHidDevice *>(HidManager::find_free(HidDevice::BUS_USB));

	if (!h) {
		tlog_alert(LogSub_Usb, "%u.%u: HID, ignored: too many keyboards and mice", dev_addr,
			   idx);
		return;
	}
	h->dev_addr = dev_addr;
	h->idx = idx;
	h->desc_len = desc_len;
	memcpy(h->desc, desc, desc_len);
	HidManager::claim(h, roles);
	tlog_info(LogSub_Usb, "%u.%u: HID, protocol %u, report descriptor %u bytes, %s%s",
		  dev_addr, idx, tuh_hid_interface_protocol(dev_addr, idx), desc_len,
		  roles & HidDevice::ROLE_KEYBOARD ? "keyboard " : "",
		  roles & HidDevice::ROLE_MOUSE ? "mouse" : "");
	tuh_hid_receive_report(dev_addr, idx);
}

void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t idx, const uint8_t *report,
				uint16_t len)
{
	UsbHidDevice *h = hid_find(dev_addr, idx);

	/* TinyUSB hands a failed transfer over as a report, empty */
	if (!len)
		tlog_debug(LogSub_Usb, "%u.%u: empty report, transfer failed?", dev_addr, idx);
	if (h)
		h->queue_report(h->desc, h->desc_len, report, len);

	/* Ask for the next report. Nothing asks again if this fails, but it only fails for a
	 * device going away, and tuh_hid_umount_cb() follows: TinyUSB doesn't find the device
	 * or the interface, or Pico-PIO-USB doesn't find the endpoint. Pico-PIO-USB marks the
	 * endpoint free when the transfer completes, even a failed one, before TinyUSB calls
	 * this, so the endpoint isn't busy here.
	 */
	if (!tuh_hid_receive_report(dev_addr, idx))
		tlog_alert(LogSub_Usb, "%u.%u: can't receive reports", dev_addr, idx);
}

void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t idx)
{
	UsbHidDevice *h = hid_find(dev_addr, idx);

	if (!h)
		return;
	HidManager::release(h);
	tlog_info(LogSub_Usb, "%u.%u: gone", dev_addr, idx);
}
