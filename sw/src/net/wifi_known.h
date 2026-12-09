#ifndef __WIFI_KNOWN_H
#define __WIFI_KNOWN_H

/*
 * The saved Wi-Fi networks, the other settings and the countries, for
 * both of the module's implementations (wifi.h). Each network has its own
 * slot in the settings, kv_key("WFN0") to "WFN7": its SSID, its key, its
 * security, and a sequence number, the highest for the network joined
 * last. Saving a network rewrites only its slot. The keys sit in flash
 * as they are.
 */

#include <cstdint>

#include "tdl_kvstore.h"

#include "wifi.h"

namespace Wifi {

	/* Both implementations' settings, besides the slots: on or off, power save,
	 * Favor Wifi and aggregation, one byte each, and the country, its two letters
	 */
	static const uint32_t SETTING_ON = Tdl::kv_key("WIFI");
	static const uint32_t SETTING_POWER_SAVE = Tdl::kv_key("WFPS");
	static const uint32_t SETTING_FAVOR_WIFI = Tdl::kv_key("WFFV");
	static const uint32_t SETTING_AGGREGATION = Tdl::kv_key("WFAG");
	static const uint32_t SETTING_COUNTRY = Tdl::kv_key("WFCC");

	/* Return country i's two letters, in country_names()'s order: "XX" for
	 * Worldwide
	 */
	const char *	country_code(unsigned int i);

	/* Return the index of the country whose two letters start code, or
	 * COUNTRY_NONE
	 */
	unsigned int	country_find(const char *code);

	class KnownList {
	public:
		KnownList();

		/* Read the slots from settings, which the list then writes to */
		void		load(Tdl::KVStore *settings);

		/* The networks, most recently joined first */
		inline unsigned int count() const	{ return m_count; }
		const Network *	info(unsigned int i) const;
		const char *	key(unsigned int i) const;

		/* Return the index of the network called ssid, or -1 */
		int		find(const char *ssid) const;

		/* Return which of a scan's count networks, found, to join by itself: the
		 * network joined last if the scan found it, else the saved one with the
		 * strongest signal; -1 if the scan found none saved. Among several access
		 * points of one network, the strongest.
		 */
		int		choose(const Network *found, unsigned int count) const;

		/* Save a network as the one joined last: in its own slot if it has one,
		 * else in a free one, else in the oldest network's
		 */
		void		save(const char *ssid, const char *key, Security security);

		void		forget(unsigned int i);

	private:
		/* What a slot holds in the settings */
		struct Record {
			uint32_t	seq;
			uint8_t		security;
			char		ssid[SSID_MAX + 1];
			char		key[KEY_MAX + 1];
		};

		struct Slot {
			bool		used;
			Record		rec;
			Network		net;
		};

		void		sort();
		void		write(unsigned int slot);

		Tdl::KVStore *	m_settings;
		Slot		m_slots[KNOWN_MAX];
		uint8_t		m_order[KNOWN_MAX];	/* slots, the newest first */
		unsigned int	m_count;
		uint32_t	m_seq;			/* the highest so far */
	};

}

#endif /* __WIFI_KNOWN_H */
