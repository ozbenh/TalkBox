/*
 * Wi-Fi in the simulator: a scripted fake, with no packets.
 *
 * A scan finds the networks below one after the other, then ends after
 * 3 s. Their RSSIs move by a few dB every 2 s. Joining takes a second,
 * then DHCP another, which gives 10.0.0.42. Joining fails with "Wrong
 * key" when the key is "wrong", and with "Not found" for an SSID that
 * isn't in the list. The settings keep the saved networks and on or off,
 * as on the Pico.
 */
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "tdl_common.h"
#include "tdl_timer.h"

#include "events.h"
#include "net/wifi.h"
#include "net/wifi_known.h"
#include "log_subsystems.h"

/* The script's times, in ms */
#define SCAN_MS			3000
#define JOIN_MS			1000
#define DHCP_MS			1000
#define DRIFT_MS		2000

/* Events waiting for the next poll */
#define EVENT_QUEUE_LEN		32

struct FakeNetwork {
	const char *		ssid;
	Wifi::Security		security;
	int8_t			rssi;
	uint8_t			channel;
	uint32_t		found_ms;	/* a scan finds it this long after it starts */
};

static const FakeNetwork s_fakes[] = {
	{ "TalkBox Lab",	Wifi::Security_Secured,	-48, 6,  300 },
	{ "AppleTalk Zone",	Wifi::Security_Secured,	-57, 1,  700 },
	{ "Coffee Shop",	Wifi::Security_Open,	-66, 11, 1100 },
	{ "Neighbour 5G",	Wifi::Security_Secured,	-74, 36, 1500 },
	{ "DIRECT-7F-HP OfficeJet Pro 9010", Wifi::Security_Open, -83, 6, 2000 },
	{ "Far Away",		Wifi::Security_Secured,	-90, 13, 2500 },
};

#define FAKE_COUNT	(sizeof(s_fakes) / sizeof(s_fakes[0]))

class FakeWifi : public Tdl::Poller {
public:
	FakeWifi(Tdl::KVStore *settings)
		: m_settings(settings), m_enabled(false), m_power_save(false), m_favor_wifi(false),
		  m_aggregation(false), m_country(Wifi::COUNTRY_NONE),
		  m_state(Wifi::State_Off), m_error(""), m_has_current(false), m_address(0),
		  m_bars(0), m_found_count(0), m_scanning(false), m_auto_join(false),
		  m_fake(-1), m_drift(0), m_ev_head(0), m_ev_count(0)
	{
		uint8_t b;
		char code[2];

		m_known.load(settings);
		if (settings->valid() && settings->get(Wifi::SETTING_POWER_SAVE, &b, 1) == 1)
			m_power_save = b;
		if (settings->valid() && settings->get(Wifi::SETTING_FAVOR_WIFI, &b, 1) == 1)
			m_favor_wifi = b;
		if (settings->valid() && settings->get(Wifi::SETTING_AGGREGATION, &b, 1) == 1)
			m_aggregation = b;
		if (settings->valid() && settings->get(Wifi::SETTING_COUNTRY, code, 2) == 2)
			m_country = Wifi::country_find(code);
		if (settings->valid() && settings->get(Wifi::SETTING_ON, &b, 1) == 1 && b)
			turn_on();
	}

	Tdl::EventEmitter	m_emitter;
	Tdl::KVStore *		m_settings;
	bool			m_enabled;
	bool			m_power_save;
	bool			m_favor_wifi;
	bool			m_aggregation;
	unsigned int		m_country;	/* COUNTRY_NONE until chosen */
	Wifi::State		m_state;
	const char *		m_error;
	Wifi::Network		m_current;
	bool			m_has_current;
	uint32_t		m_address;
	unsigned int		m_bars;
	Wifi::KnownList		m_known;

	Wifi::Network		m_found[Wifi::FOUND_MAX];
	unsigned int		m_found_count;
	bool			m_scanning;
	bool			m_auto_join;	/* join the best saved network when the scan ends */
	Tdl::TimeStamp		m_scan_start;

	/* The join under way: the fake, the key, when the next step is due */
	int			m_fake;
	char			m_key[Wifi::KEY_MAX + 1];
	Tdl::TimeStamp		m_step;
	Tdl::TimeStamp		m_next_drift;
	unsigned int		m_drift;

	void queue(uint32_t type, unsigned int data = 0)
	{
		if (m_ev_count == EVENT_QUEUE_LEN)
			return;
		m_ev_type[(m_ev_head + m_ev_count) % EVENT_QUEUE_LEN] = type;
		m_ev_data[(m_ev_head + m_ev_count) % EVENT_QUEUE_LEN] = data;
		m_ev_count++;
	}

	void save_setting(uint32_t key, bool on)
	{
		uint8_t b = on;

		if (m_settings->valid())
			m_settings->set(key, &b, 1);
	}

	void set_state(Wifi::State state)
	{
		if (state == m_state)
			return;
		m_state = state;
		queue(WIFI_EV_STATE);
	}

	void set_bars(unsigned int bars)
	{
		if (bars == m_bars)
			return;
		m_bars = bars;
		queue(WIFI_EV_SIGNAL);
	}

	/* The fake's RSSI now, drifting a few dB */
	int8_t rssi(unsigned int i) const
	{
		static const int8_t DRIFT[] = { 0, 2, -1, 3, -2, 1, -3, 0 };

		return s_fakes[i].rssi + DRIFT[(m_drift + i) % sizeof(DRIFT)];
	}

	int fake_index(const char *ssid) const
	{
		for (unsigned int i = 0; i < FAKE_COUNT; i++)
			if (!strcmp(s_fakes[i].ssid, ssid))
				return i;
		return -1;
	}

	void turn_on()
	{
		m_enabled = true;
		m_error = "";
		set_state(Wifi::State_Idle);
		start_scan();
		m_auto_join = true;
	}

	void turn_off()
	{
		m_enabled = false;
		m_scanning = false;
		m_auto_join = false;
		m_has_current = false;
		m_fake = -1;
		m_address = 0;
		set_bars(0);
		set_state(Wifi::State_Off);
	}

	void start_scan()
	{
		m_found_count = 0;
		m_scanning = true;
		m_scan_start = Tdl::TimeStamp::now();
	}

	void start_join(const char *ssid, const char *key, Wifi::Security security)
	{
		m_auto_join = false;
		m_error = "";
		m_address = 0;
		memset(&m_current, 0, sizeof(m_current));
		strncpy(m_current.ssid, ssid, Wifi::SSID_MAX);
		m_current.security = security;
		m_current.known = m_known.find(ssid) >= 0;
		m_has_current = true;
		strncpy(m_key, key, Wifi::KEY_MAX);
		m_key[Wifi::KEY_MAX] = 0;
		m_fake = fake_index(ssid);
		m_step = Tdl::TimeStamp::timeout_ms(JOIN_MS);
		set_bars(0);
		set_state(Wifi::State_Joining);
	}

	void fail(const char *error)
	{
		m_error = error;
		m_fake = -1;
		set_bars(0);
		set_state(Wifi::State_Failed);
	}

	void join_step()
	{
		if (!m_step.reached())
			return;
		if (m_state == Wifi::State_Joining) {
			if (m_fake < 0) {
				fail("Not found");
			} else if (s_fakes[m_fake].security == Wifi::Security_Secured &&
				   (!strcmp(m_key, "wrong") || !m_key[0])) {
				fail("Wrong key");
			} else {
				m_current.rssi = rssi(m_fake);
				m_current.channel = s_fakes[m_fake].channel;
				m_known.save(m_current.ssid, m_key, m_current.security);
				m_current.known = true;
				queue(WIFI_EV_KNOWN);
				set_bars(Wifi::bars_for(m_current.rssi));
				m_step = Tdl::TimeStamp::timeout_ms(DHCP_MS);
				set_state(Wifi::State_NoAddress);
			}
		} else if (m_state == Wifi::State_NoAddress) {
			/* 10.0.0.42, in network order */
			m_address = 10 | 42u << 24;
			set_state(Wifi::State_Up);
		}
	}

	/* The scan ended on its own: join the saved network it found that
	 * KnownList::choose() picks
	 */
	void auto_join()
	{
		m_auto_join = false;

		int best = m_known.choose(m_found, m_found_count);

		if (best < 0)
			return;

		int k = m_known.find(m_found[best].ssid);

		start_join(m_found[best].ssid, m_known.key(k), m_found[best].security);
	}

	void scan_step()
	{
		uint64_t t = Tdl::TimeStamp::now().get_ms() - m_scan_start.get_ms();

		for (unsigned int i = 0; i < FAKE_COUNT; i++) {
			if (t < s_fakes[i].found_ms || m_found_count == Wifi::FOUND_MAX)
				continue;

			unsigned int j;

			for (j = 0; j < m_found_count; j++)
				if (!strcmp(m_found[j].ssid, s_fakes[i].ssid))
					break;
			if (j < m_found_count)
				continue;

			Wifi::Network *n = &m_found[m_found_count];

			memset(n, 0, sizeof(*n));
			strcpy(n->ssid, s_fakes[i].ssid);
			n->security = s_fakes[i].security;
			n->rssi = rssi(i);
			n->channel = s_fakes[i].channel;
			n->known = m_known.find(n->ssid) >= 0;
			queue(WIFI_EV_FOUND_NEW, m_found_count);
			m_found_count++;
		}
		if (t >= SCAN_MS) {
			m_scanning = false;
			queue(WIFI_EV_SCAN_DONE);
			if (m_auto_join)
				auto_join();
		}
	}

	/* The RSSIs move: the joined network's, and the scan's */
	void drift_step()
	{
		if (!m_next_drift.reached())
			return;
		m_next_drift = Tdl::TimeStamp::timeout_ms(DRIFT_MS);
		m_drift++;
		for (unsigned int i = 0; i < m_found_count; i++) {
			int f = fake_index(m_found[i].ssid);

			if (f >= 0 && m_found[i].rssi != rssi(f)) {
				m_found[i].rssi = rssi(f);
				queue(WIFI_EV_FOUND_UPDATE, i);
			}
		}
		if (m_has_current && m_fake >= 0 &&
		    (m_state == Wifi::State_NoAddress || m_state == Wifi::State_Up)) {
			m_current.rssi = rssi(m_fake);
			set_bars(Wifi::bars_for(m_current.rssi));
		}
	}

	/* After forget(), the scan results of a network no longer saved lose their mark */
	void mark_known()
	{
		for (unsigned int i = 0; i < m_found_count; i++) {
			bool known = m_known.find(m_found[i].ssid) >= 0;

			if (known != m_found[i].known) {
				m_found[i].known = known;
				queue(WIFI_EV_FOUND_UPDATE, i);
			}
		}
		if (m_has_current)
			m_current.known = m_known.find(m_current.ssid) >= 0;
	}

protected:
	void poll()
	{
		if (m_enabled) {
			if (m_scanning)
				scan_step();
			if (m_state == Wifi::State_Joining || m_state == Wifi::State_NoAddress)
				join_step();
			drift_step();
		}

		/* Last: a receiver may call us back */
		while (m_ev_count) {
			uint32_t type = m_ev_type[m_ev_head];
			uint32_t data = m_ev_data[m_ev_head];

			m_ev_head = (m_ev_head + 1) % EVENT_QUEUE_LEN;
			m_ev_count--;
			m_emitter.emit(type, data);
		}
	}

private:
	uint32_t		m_ev_type[EVENT_QUEUE_LEN];
	unsigned int		m_ev_data[EVENT_QUEUE_LEN];
	unsigned int		m_ev_head;
	unsigned int		m_ev_count;
};

static FakeWifi *s_wifi;

static const uint8_t FAKE_MAC[6] = { 0x28, 0xcd, 0xc1, 0x0a, 0x0b, 0x0c };

bool Wifi::init(Tdl::PollLoop *loop, Tdl::KVStore *settings)
{
	if (!s_wifi) {
		s_wifi = new FakeWifi(settings);
		s_wifi->attach(loop);
	}
	return true;
}

void Wifi::set_event_target(Tdl::EventReceiver *target)
{
	if (s_wifi)
		s_wifi->m_emitter.set_target(target);
}

void Wifi::set_enabled(bool on)
{
	if (!s_wifi || on == s_wifi->m_enabled)
		return;
	s_wifi->save_setting(SETTING_ON, on);
	if (on)
		s_wifi->turn_on();
	else
		s_wifi->turn_off();
}

bool Wifi::enabled()
{
	return s_wifi && s_wifi->m_enabled;
}

void Wifi::set_power_save(bool on)
{
	if (!s_wifi || on == s_wifi->m_power_save)
		return;
	s_wifi->m_power_save = on;
	s_wifi->save_setting(SETTING_POWER_SAVE, on);
}

bool Wifi::power_save()
{
	return s_wifi && s_wifi->m_power_save;
}

void Wifi::set_favor_wifi(bool on)
{
	if (!s_wifi || on == s_wifi->m_favor_wifi)
		return;
	s_wifi->m_favor_wifi = on;
	s_wifi->save_setting(SETTING_FAVOR_WIFI, on);
}

bool Wifi::favor_wifi()
{
	return s_wifi && s_wifi->m_favor_wifi;
}

void Wifi::set_aggregation(bool on)
{
	if (!s_wifi || on == s_wifi->m_aggregation)
		return;
	s_wifi->m_aggregation = on;
	s_wifi->save_setting(SETTING_AGGREGATION, on);
}

bool Wifi::aggregation()
{
	return s_wifi && s_wifi->m_aggregation;
}

unsigned int Wifi::country()
{
	return s_wifi ? s_wifi->m_country : COUNTRY_NONE;
}

/* The fake has no radio to give it to: keep it, and say so */
void Wifi::set_country(unsigned int i)
{
	if (!s_wifi || i >= country_count() || i == s_wifi->m_country)
		return;
	s_wifi->m_country = i;
	if (s_wifi->m_settings->valid())
		s_wifi->m_settings->set(SETTING_COUNTRY, country_code(i), 2);
	tlog_info(LogSub_Wifi, "country %.2s", country_code(i));
}

Wifi::State Wifi::state()
{
	return s_wifi ? s_wifi->m_state : State_Off;
}

const char *Wifi::error()
{
	return s_wifi ? s_wifi->m_error : "";
}

const Wifi::Network *Wifi::current()
{
	return s_wifi && s_wifi->m_has_current ? &s_wifi->m_current : nullptr;
}

uint32_t Wifi::address()
{
	return s_wifi ? s_wifi->m_address : 0;
}

unsigned int Wifi::bars()
{
	return s_wifi ? s_wifi->m_bars : 0;
}

const uint8_t *Wifi::mac()
{
	return FAKE_MAC;
}

void Wifi::scan_start()
{
	if (s_wifi && s_wifi->m_enabled)
		s_wifi->start_scan();
}

void Wifi::scan_stop()
{
	if (s_wifi)
		s_wifi->m_scanning = false;
}

bool Wifi::scanning()
{
	return s_wifi && s_wifi->m_scanning;
}

unsigned int Wifi::found_count()
{
	return s_wifi ? s_wifi->m_found_count : 0;
}

const Wifi::Network *Wifi::found_info(unsigned int i)
{
	if (!s_wifi || i >= s_wifi->m_found_count)
		return nullptr;
	return &s_wifi->m_found[i];
}

void Wifi::join(const char *ssid, const char *key, Security security)
{
	if (s_wifi && s_wifi->m_enabled)
		s_wifi->start_join(ssid, key, security);
}

unsigned int Wifi::known_count()
{
	return s_wifi ? s_wifi->m_known.count() : 0;
}

const Wifi::Network *Wifi::known_info(unsigned int i)
{
	return s_wifi ? s_wifi->m_known.info(i) : nullptr;
}

void Wifi::forget(unsigned int i)
{
	if (!s_wifi || i >= s_wifi->m_known.count())
		return;
	s_wifi->m_known.forget(i);
	s_wifi->mark_known();
	s_wifi->queue(WIFI_EV_KNOWN);
}

void Wifi::join_known(unsigned int i)
{
	const Network *n = s_wifi ? s_wifi->m_known.info(i) : nullptr;

	if (n && s_wifi->m_enabled) {
		/* Copies: saving the network again moves the list */
		Network net = *n;
		char key[KEY_MAX + 1];

		strcpy(key, s_wifi->m_known.key(i));
		s_wifi->start_join(net.ssid, key, net.security);
	}
}

/* The simulator has no radio */
void Wifi::radio_report()
{
	tlog_info(LogSub_Wifi, "no radio in the simulator");
}

void Wifi::radio_power_step(int)
{
	radio_report();
}
