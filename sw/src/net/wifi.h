#ifndef __WIFI_H
#define __WIFI_H

/*
 * Wi-Fi as the rest of TalkBox sees it: on or off, scanning, joining a
 * network, the saved networks, the address and the signal. The packets
 * take another path.
 *
 * One implementation per build: wifi_pico/ on the Pico, sim/wifi_sim.cpp
 * in the simulator (a scripted fake).
 *
 * The module sends its changes as events (WIFI_EV_* in events.h) to the
 * event target, from the poll loop, never from inside a call to one of
 * these functions.
 */

#include <cstdint>

#include "tdl_event.h"
#include "tdl_poll.h"
#include "tdl_kvstore.h"

namespace Wifi {

	enum Security {
		Security_Open,
		Security_Secured,	/* WPA2 or WPA3, personal: the module picks the mode */
	};

	enum State {
		State_Off,		/* turned off: the radio's Wi-Fi side is down */
		State_Idle,		/* on, no network chosen or none in range */
		State_Joining,
		State_NoAddress,	/* on the network, waiting for DHCP */
		State_Up,
		State_Failed,		/* error() says why: wrong key, not found */
	};

	struct Network {
		char		ssid[33];	/* NUL-terminated */
		Security	security;
		int8_t		rssi;		/* dBm: scan results and the joined network */
		uint8_t		channel;
		bool		known;		/* in the saved list */
	};

	static const unsigned int KNOWN_MAX = 8;
	static const unsigned int FOUND_MAX = 16;
	static const unsigned int SSID_MAX = 32;
	static const unsigned int KEY_MAX = 63;

	/* The bars for an RSSI in dBm, 0 to 3, as bars() gives them */
	static inline unsigned int bars_for(int rssi)
	{
		return rssi >= -60 ? 3 : rssi >= -70 ? 2 : rssi >= -80 ? 1 : 0;
	}

	/* Start, attached to loop, with the settings to keep the saved networks in.
	 * Return false if Wi-Fi can't run. If the settings say on, turn on, and join the
	 * best saved network in range.
	 */
	bool		init(Tdl::PollLoop *loop, Tdl::KVStore *settings);

	/* Where the events go, nullptr for nowhere */
	void		set_event_target(Tdl::EventReceiver *target);

	/* On and off, and power save, which the module keeps in the settings */
	void		set_enabled(bool on);
	bool		enabled();
	void		set_power_save(bool on);
	bool		power_save();

	/* Favor Wifi, which the module keeps in the settings. The module does nothing
	 * else with it, and main.cpp gives Bluetooth its longest intervals (bt.h) while
	 * it is on.
	 */
	void		set_favor_wifi(bool on);
	bool		favor_wifi();

	/* Aggregation, off until turned on, which the module keeps in the settings. Off,
	 * the radio sends each frame on its own, and never asks the access point for a
	 * BlockAck session. Some access points strip the SNAP header from AARP frames
	 * once a station has one: Linux's mac80211 does on its fast receive path, when it
	 * converts the frames itself instead of the Wi-Fi chip. Then the AppleTalk nodes
	 * on the wire ignore the box's AARP. On, the box sends faster. Changing it while
	 * on a network leaves it and joins it again.
	 */
	void		set_aggregation(bool on);
	bool		aggregation();

	/* The countries the radio knows, by name, Worldwide first and the others in
	 * alphabetical order, and the one chosen, which the module keeps in the
	 * settings. Until one is chosen, country() returns COUNTRY_NONE and the radio
	 * uses Worldwide, where it may only listen on channels 12 and 13, so it finds
	 * an access point there slowly, or not at all. Choosing a country while on a
	 * network leaves it and joins it again.
	 */
	static const unsigned int COUNTRY_NONE = ~0u;
	unsigned int		country_count();
	const char *const *	country_names();
	unsigned int		country();
	void			set_country(unsigned int i);

	State		state();
	const char *	error();		/* a fixed string, "" if none */
	const Network *	current();		/* the joined or joining network, or nullptr */
	uint32_t	address();		/* IPv4, in network order; 0 until DHCP answers */
	unsigned int	bars();			/* 0 to 3, from the RSSI, for the icon */
	const uint8_t *	mac();			/* 6 bytes */

	/* Scanning, as Bt's: scan_start() clears the results. Until the next
	 * scan_start(), the module only adds to them (WIFI_EV_FOUND_NEW) or updates them
	 * in place (WIFI_EV_FOUND_UPDATE), so an index and its pointer stay valid until
	 * then. scan_stop() only stops listening: the chip finishes its scan.
	 */
	void		scan_start();
	void		scan_stop();
	bool		scanning();
	unsigned int	found_count();
	const Network *	found_info(unsigned int i);

	/* Join a network. key is "" for an open one. On success, the module saves it and
	 * joins it again after a reset.
	 */
	void		join(const char *ssid, const char *key, Security security);

	/* The saved networks, most recently joined first. The keys never leave the
	 * module. known_info()'s pointer stays valid until the next WIFI_EV_KNOWN.
	 */
	unsigned int	known_count();
	const Network *	known_info(unsigned int i);
	void		forget(unsigned int i);

	/* Join saved network i */
	void		join_known(unsigned int i);

	/* Need a decision on UI: 'r' on the console. Print the radio's country, the
	 * transmit power limit we ask the chip for, and the RSSI.
	 */
	void		radio_report();

	/* Need a decision on UI: '-', '+' and '=' on the console. Move the transmit power
	 * limit we ask the chip for by step quarter-dBm, or remove the limit when step is 0,
	 * then print the radio's state. The chip never goes past its country's limits.
	 */
	void		radio_power_step(int step);
}

#endif /* __WIFI_H */
