/*
 * The saved Wi-Fi networks, and the countries (wifi_known.h)
 */
#include <cstdio>
#include <cstring>

#include "log_subsystems.h"
#include "wifi_known.h"

namespace Wifi {

	/* The countries of the CYW43 driver's list (cyw43_country.h), Worldwide first, the
	 * others in alphabetical order, and their two letters in the same order
	 */
	static const char *const COUNTRY_NAMES[] = {
		"Worldwide",
		"Australia",
		"Austria",
		"Belgium",
		"Brazil",
		"Canada",
		"Chile",
		"China",
		"Colombia",
		"Czech Republic",
		"Denmark",
		"Estonia",
		"Finland",
		"France",
		"Germany",
		"Greece",
		"Hong Kong",
		"Hungary",
		"Iceland",
		"India",
		"Israel",
		"Italy",
		"Japan",
		"Kenya",
		"Latvia",
		"Liechtenstein",
		"Lithuania",
		"Luxembourg",
		"Malaysia",
		"Malta",
		"Mexico",
		"Netherlands",
		"New Zealand",
		"Nigeria",
		"Norway",
		"Peru",
		"Philippines",
		"Poland",
		"Portugal",
		"Singapore",
		"Slovakia",
		"Slovenia",
		"South Africa",
		"South Korea",
		"Spain",
		"Sweden",
		"Switzerland",
		"Taiwan",
		"Thailand",
		"Turkey",
		"United Kingdom",
		"United States",
	};
	static const char COUNTRY_CODES[][3] = {
		"XX", "AU", "AT", "BE", "BR", "CA", "CL", "CN", "CO", "CZ", "DK", "EE",
		"FI", "FR", "DE", "GR", "HK", "HU", "IS", "IN", "IL", "IT", "JP", "KE",
		"LV", "LI", "LT", "LU", "MY", "MT", "MX", "NL", "NZ", "NG", "NO", "PE",
		"PH", "PL", "PT", "SG", "SK", "SI", "ZA", "KR", "ES", "SE", "CH", "TW",
		"TH", "TR", "GB", "US",
	};

	static const unsigned int COUNTRIES = sizeof(COUNTRY_NAMES) / sizeof(COUNTRY_NAMES[0]);
	static_assert(sizeof(COUNTRY_CODES) / sizeof(COUNTRY_CODES[0]) == COUNTRIES,
		      "a name for each country, and two letters");

	unsigned int country_count()
	{
		return COUNTRIES;
	}

	const char *const *country_names()
	{
		return COUNTRY_NAMES;
	}

	const char *country_code(unsigned int i)
	{
		return i < COUNTRIES ? COUNTRY_CODES[i] : COUNTRY_CODES[0];
	}

	unsigned int country_find(const char *code)
	{
		for (unsigned int i = 0; i < COUNTRIES; i++)
			if (code[0] == COUNTRY_CODES[i][0] && code[1] == COUNTRY_CODES[i][1])
				return i;
		return COUNTRY_NONE;
	}

	static const uint32_t SLOT_KEYS[KNOWN_MAX] = {
		Tdl::kv_key("WFN0"), Tdl::kv_key("WFN1"), Tdl::kv_key("WFN2"),
		Tdl::kv_key("WFN3"), Tdl::kv_key("WFN4"), Tdl::kv_key("WFN5"),
		Tdl::kv_key("WFN6"), Tdl::kv_key("WFN7"),
	};

	KnownList::KnownList()
		: m_settings(nullptr), m_slots(), m_order(), m_count(0), m_seq(0)
	{
	}

	void KnownList::load(Tdl::KVStore *settings)
	{
		m_settings = settings;
		for (unsigned int i = 0; i < KNOWN_MAX; i++) {
			Slot *s = &m_slots[i];

			s->used = settings && settings->valid() &&
				  settings->get(SLOT_KEYS[i], &s->rec, sizeof(s->rec)) ==
				  (int)sizeof(s->rec);
			if (!s->used)
				continue;
			/* Never trust what flash holds to end its strings */
			s->rec.ssid[SSID_MAX] = 0;
			s->rec.key[KEY_MAX] = 0;
			if (s->rec.seq > m_seq)
				m_seq = s->rec.seq;
		}
		sort();
	}

	/* Order the used slots, the highest sequence number first, and fill in their
	 * Networks
	 */
	void KnownList::sort()
	{
		m_count = 0;
		for (unsigned int i = 0; i < KNOWN_MAX; i++) {
			Slot *s = &m_slots[i];

			if (!s->used)
				continue;
			memset(&s->net, 0, sizeof(s->net));
			strcpy(s->net.ssid, s->rec.ssid);
			s->net.security = s->rec.security ? Security_Secured : Security_Open;
			s->net.known = true;

			unsigned int at = m_count++;

			while (at && m_slots[m_order[at - 1]].rec.seq < s->rec.seq) {
				m_order[at] = m_order[at - 1];
				at--;
			}
			m_order[at] = i;
		}
	}

	const Network *KnownList::info(unsigned int i) const
	{
		return i < m_count ? &m_slots[m_order[i]].net : nullptr;
	}

	const char *KnownList::key(unsigned int i) const
	{
		return i < m_count ? m_slots[m_order[i]].rec.key : "";
	}

	int KnownList::find(const char *ssid) const
	{
		for (unsigned int i = 0; i < m_count; i++)
			if (!strcmp(m_slots[m_order[i]].rec.ssid, ssid))
				return i;
		return -1;
	}

	int KnownList::choose(const Network *found, unsigned int count) const
	{
		int last = -1, strongest = -1;

		for (unsigned int i = 0; i < count; i++) {
			int k = find(found[i].ssid);

			if (k < 0)
				continue;
			if (strongest < 0 || found[i].rssi > found[strongest].rssi)
				strongest = i;
			if (k == 0 && (last < 0 || found[i].rssi > found[last].rssi))
				last = i;
		}
		return last >= 0 ? last : strongest;
	}

	void KnownList::write(unsigned int slot)
	{
		if (!m_settings || !m_settings->valid())
			return;

		const Slot *s = &m_slots[slot];
		int err = s->used ? m_settings->set(SLOT_KEYS[slot], &s->rec, sizeof(s->rec)) :
				    m_settings->del(SLOT_KEYS[slot]);

		if (err)
			tlog_alert(LogSub_Wifi, "saving network %u: error %d", slot, err);
	}

	void KnownList::save(const char *ssid, const char *key, Security security)
	{
		int i = find(ssid);
		unsigned int slot;

		if (i >= 0) {
			slot = m_order[i];
		} else if (m_count < KNOWN_MAX) {
			for (slot = 0; m_slots[slot].used; slot++)
				;
		} else {
			slot = m_order[m_count - 1];
		}

		Record *r = &m_slots[slot].rec;

		/* The last network again, with the same key: nothing to write */
		if (i == 0 && !strcmp(r->key, key) && r->security == (security == Security_Secured))
			return;
		memset(r, 0, sizeof(*r));
		r->seq = ++m_seq;
		r->security = security == Security_Secured;
		strncpy(r->ssid, ssid, SSID_MAX);
		strncpy(r->key, key, KEY_MAX);
		m_slots[slot].used = true;
		write(slot);
		sort();
	}

	void KnownList::forget(unsigned int i)
	{
		if (i >= m_count)
			return;

		unsigned int slot = m_order[i];

		memset(&m_slots[slot], 0, sizeof(m_slots[slot]));
		write(slot);
		sort();
	}

}
