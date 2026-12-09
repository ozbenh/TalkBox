#ifndef __EVENTS_H
#define __EVENTS_H

/*
 * The application's events, all in one place since event types are
 * global. A type is a class in the top 16 bits and a code in the bottom
 * 16, so that a receiver can tell the classes apart (EV_CLASS()).
 */

#include <cstdint>

#define EV_MAKE(cls, code)	(((uint32_t)(cls) << 16) | (code))
#define EV_CLASS(type)		((type) >> 16)

enum {
	EV_CLASS_UI = 1,
	EV_CLASS_BT,
	EV_CLASS_ADB,
	EV_CLASS_HID,
	EV_CLASS_WIFI,
};

/* UI events, from the buttons and the serial console */
enum {
	UI_EV_PREV = EV_MAKE(EV_CLASS_UI, 1),
	UI_EV_NEXT,
	UI_EV_OK,
	UI_EV_BACK,
	UI_EV_FONT,	/* data: the text font chosen, or Tdl::ListPageSelector::CANCELLED */
	UI_EV_SAVER,	/* data: the screen saver chosen, or Tdl::ListPageSelector::CANCELLED */
	UI_EV_FACTORY_RESET,	/* data: 1 for Yes, else no */
	UI_EV_PREV_UP,	/* Up released */
	UI_EV_NEXT_UP,	/* Down released */
	UI_EV_OK_LONG,	/* OK held: a page that doesn't take it gets UI_EV_BACK */
	UI_EV_BACK_LONG,	/* Back held: a page that doesn't take it gets UI_EV_BACK */
	/* The Wi-Fi pages' editors and selector closed (ui_wifi.cpp). data: the
	 * EditPage's CONFIRMED or CANCELLED, or the option chosen
	 */
	UI_EV_WIFI_SSID,
	UI_EV_WIFI_SECURITY,
	UI_EV_WIFI_KEY,
	UI_EV_WIFI_COUNTRY,
	UI_EV_LT_MODE,		/* the LocalTalk page's selectors closed (ui.cpp). data: */
	UI_EV_LT_CABLE,		/* the option chosen, or ListPageSelector::CANCELLED */
};

/* Bluetooth events (bt.h) */
enum {
	BT_EV_KNOWN = EV_MAKE(EV_CLASS_BT, 1),	/* known devices changed: re-read them */
	BT_EV_FOUND_NEW,	/* data: index of a new scan result */
	BT_EV_FOUND_UPDATE,	/* data: index of a scan result that changed */
	BT_EV_SCAN_DONE,	/* the scan stopped on its own */
	BT_EV_PAIR,		/* pair_state() changed */
	BT_EV_CONNECTION,	/* a device connected, disconnected, or started or stopped connecting */
};

/* Wi-Fi events (net/wifi.h) */
enum {
	WIFI_EV_STATE = EV_MAKE(EV_CLASS_WIFI, 1),	/* state() changed */
	WIFI_EV_SIGNAL,		/* bars() changed */
	WIFI_EV_FOUND_NEW,	/* data: index of a new scan result */
	WIFI_EV_FOUND_UPDATE,	/* data: index of a scan result that changed */
	WIFI_EV_SCAN_DONE,	/* the scan ended */
	WIFI_EV_KNOWN,		/* the saved networks changed: re-read them */
};

/* HID events (hid_manager.h) */
enum {
	HID_EV_DEVICES = EV_MAKE(EV_CLASS_HID, 1),	/* a device was claimed or released */
};

#endif /* __EVENTS_H */
