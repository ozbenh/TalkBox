#ifndef __BT_H
#define __BT_H

/*
 * Bluetooth as the rest of TalkBox sees it: the devices, scanning,
 * pairing, forgetting, and whether a keyboard and a mouse are connected.
 * The HID reports of the connected devices take another path.
 *
 * One implementation per build: bt_pico/ on the Pico, sim/bt_sim.cpp
 * in the simulator (a scripted fake).
 *
 * Changes are sent as events (BT_EV_* in events.h) to the event target.
 * They are sent from the poll loop, never from inside a call to one of
 * these functions.
 */

#include <cstdint>

#include "tdl_event.h"
#include "tdl_poll.h"
#include "tdl_async_event.h"
#include "tdl_kvstore.h"

namespace Bt {

	/* Classic addresses are public; LE ones are public or random */
	enum AddrType {
		ADDR_CLASSIC,
		ADDR_LE_PUBLIC,
		ADDR_LE_RANDOM,
	};

	struct Address {
		uint8_t		bytes[6];
		AddrType	type;
	};

	enum Kind {
		KIND_UNKNOWN,
		KIND_KEYBOARD,
		KIND_MOUSE,
		KIND_COMBO,	/* keyboard and mouse */
	};

	struct Device {
		Address		addr;
		char		name[32];	/* "" until known: names can arrive late */
		Kind		kind;
		bool		paired;
		bool		connected;
		int8_t		rssi;		/* scan results only */
		bool		connecting;	/* remembered devices: after connect() */
	};

	/* One pairing at a time */
	enum PairState {
		PAIR_IDLE,
		PAIR_CONNECTING,
		PAIR_AUTHENTICATING,
		PAIR_PASSKEY,		/* type pair_passkey() on the keyboard */
		PAIR_DONE,
		PAIR_FAILED,		/* pair_error() says why */
		PAIR_CANCELLED,
	};

	/* Whether Bluetooth is on, a byte in the settings (on without it) */
	static const uint32_t SETTING_ON = Tdl::kv_key("BTON");

	/* The most remembered devices, and scan results */
	static const unsigned int KNOWN_MAX = 8;
	static const unsigned int FOUND_MAX = 16;

	/* Start, attached to loop (nullptr for the default loop), on or off
	 * as SETTING_ON in settings says. false if Bluetooth can't run. Each
	 * connected keyboard or mouse gets one of Bluetooth's HID devices
	 * (hid_manager.h), which BTstack's side feeds its reports.
	 */
	bool		init(Tdl::PollLoop *loop, Tdl::KVStore *settings);

	/* Turn Bluetooth on or off, and keep the choice in the settings.
	 * Off, the radio does nothing for Bluetooth, which leaves it all to
	 * Wi-Fi: no scan or pairing (scan_start() and pair_start() do
	 * nothing), the devices disconnected, and none connected again, by
	 * either side, until it is on. The remembered devices stay, and
	 * forget() still works.
	 */
	void		set_enabled(bool on);
	bool		enabled();

	/* Copy the box's Bluetooth address into addr, and return true, once the chip is
	 * up; false before
	 */
	bool		address(uint8_t addr[6]);

	/* How often the connected devices and the box talk: LE devices' connection
	 * interval, Classic devices' sniff interval. It decides how smoothly a mouse
	 * moves, and how much of the shared radio Wi-Fi keeps: PACE_FAST every 7.5 to
	 * 15 ms, for when Wi-Fi is off, PACE_BALANCED every 15 to 30 ms, and PACE_SLOW
	 * every 30 to 50 ms, for Favor Wifi (net/wifi.h). The connected devices move to
	 * the new pace at once. Bluetooth starts at PACE_BALANCED, and main.cpp picks
	 * the pace. A Classic device gets the pace's sniff interval when its link is
	 * active: one that went to sniff mode by itself keeps its own.
	 */
	enum Pace {
		PACE_FAST,
		PACE_BALANCED,
		PACE_SLOW,
	};

	void		set_pace(Pace pace);

	/* Where the events go, nullptr for nowhere */
	void		set_event_target(Tdl::EventReceiver *target);

	/* For the main screen */
	bool		busy();		/* scanning or pairing */

	/* Remembered devices. The list changes (BT_EV_KNOWN) when a
	 * pairing is done, which adds a device at the end, or a device is
	 * forgotten, which moves the ones after it. known_info() is device
	 * i, nullptr if there is none: the pointer stays valid until the
	 * next poll or forget().
	 */
	unsigned int	known_count();
	const Device *	known_info(unsigned int i);
	void		forget(const Address *addr);

	/* Disconnect a remembered device and leave it disconnected, across
	 * restarts, until connect(): the box stops looking for it, and refuses
	 * it when it calls. connect() undoes that at once, and the device shows
	 * as connecting (Device::connecting): a Classic device until the box's
	 * call to it connects or fails, an LE device until it comes back, when
	 * it next advertises. disconnect(), forget() and turning Bluetooth off
	 * end connecting too. Each change is a BT_EV_CONNECTION.
	 */
	void		connect(const Address *addr);
	void		disconnect(const Address *addr);

	/* Scanning, for HID devices that aren't remembered already.
	 * scan_start() clears the results.
	 * They are only added to (BT_EV_FOUND_NEW) or updated in place
	 * (BT_EV_FOUND_UPDATE), so an index, and the pointer found_info()
	 * returns for it, stay valid until the next scan_start(). A scan
	 * runs until scan_stop(), or until it stops on its own
	 * (BT_EV_SCAN_DONE): the results are full, or pairing started.
	 */
	void		scan_start();
	void		scan_stop();
	bool		scanning();
	unsigned int	found_count();
	const Device *	found_info(unsigned int i);

	/* Pairing: each change of pair_state() is a BT_EV_PAIR. Done, the
	 * device is remembered and connected. pair_stop() cancels a
	 * pairing in progress, or goes back to PAIR_IDLE after one.
	 */
	void		pair_start(const Address *addr);
	void		pair_stop();
	PairState	pair_state();
	uint32_t	pair_passkey();
	const char *	pair_error();	/* a fixed string, "" if none */
};

#endif /* __BT_H */
