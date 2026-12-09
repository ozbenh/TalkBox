/*
 * Wi-Fi on the Pico W's CYW43 (wifi.h), with lwIP for DHCP.
 *
 * WifiPoller runs everything from the main loop:
 * - Off to on: cyw43_arch_enable_sta_mode(), which blocks for about
 *   150 ms, the country, aggregation and power save settings, then a scan. When the scan ends,
 *   join the strongest saved network in it. When the scan finds none, or
 *   the join fails, scan again: at once the first time, then RETRY_STEP_MS
 *   later, one step more each time, up to RETRY_MAX_MS. The count starts
 *   over when Wi-Fi comes on and when a join succeeds.
 * - Joining: cyw43_arch_wifi_connect_async(), then the link status at
 *   each poll. CYW43_LINK_NONET and CYW43_LINK_BADAUTH can pass, so only
 *   a few seconds of them count. A secured network first gets
 *   CYW43_AUTH_WPA3_WPA2_AES_PSK, then CYW43_AUTH_WPA2_MIXED_PSK if that
 *   fails with either: the chip also answers NONET when the network's
 *   security doesn't match the one asked for, and BADAUTH when a WPA/WPA2
 *   network's group key is TKIP. A join first leaves the network the
 *   driver is on, and starts LEAVE_MS later (join_soon()).
 *
 * The console shows each step: the networks the scan finds, with the
 * chip's auth bits, the join's link status and join state as they
 * change, and why a join failed.
 * - Up: the RSSI every RSSI_MS (an ioctl). When the link drops, join
 *   again after a delay that doubles each time, up to 30 s.
 * - On to off: cyw43_arch_disable_sta_mode(), which leaves the network.
 *
 * The scan's callback runs in the CYW43's async context. It merges each
 * result into the scan list, one entry per SSID with the strongest RSSI,
 * and marks it new or changed. The poller copies the list for the pages
 * under the context's lock, and sends the events.
 */
#include <cstdio>
#include <cstring>

#include "pico/cyw43_arch.h"
#include "lwip/netif.h"

#include "tdl_common.h"
#include "tdl_timer.h"

#include "log_subsystems.h"

#include "events.h"
#include "init.h"
#include "wifi.h"
#include "wifi_known.h"

/* While on with nothing joined, the waits before the next scan for a saved network:
 * none after the first failure, then RETRY_STEP_MS more after each, up to RETRY_MAX_MS
 */
#define RETRY_STEP_MS		10000
#define RETRY_MAX_MS		30000
/* How long CYW43_LINK_NONET or CYW43_LINK_BADAUTH must last to count */
#define LINK_ERROR_MS		6000
/* The longest a join may take, to an address */
#define JOIN_TIMEOUT_MS		30000
/* How long a join waits after leaving a network: the chip's DISASSOC event, which
 * clears the driver's join state, must come before the new join starts
 */
#define LEAVE_MS		500
#define RSSI_MS			5000
/* After the link drops: the first delay before joining again, and the longest */
#define REJOIN_FIRST_MS		2000
#define REJOIN_MAX_MS		30000

/* Events waiting for the next poll */
#define EVENT_QUEUE_LEN		32

/* The scan's auth_mode bits (cyw43_ll.c): WEP, WPA, WPA2 */
#define SCAN_AUTH_ANY		0x7

/* Need a decision on UI: the transmit power limit the chip has with none asked for, in
 * quarter-dBm
 */
#define QTXPOWER_NONE		127

namespace {

	/* For the main loop, before touching what the scan's callback touches */
	void lock()
	{
		async_context_acquire_lock_blocking(cyw43_arch_async_context());
	}

	void unlock()
	{
		async_context_release_lock(cyw43_arch_async_context());
	}

	/* A link status, for the console */
	const char *link_name(int link)
	{
		switch (link) {
		case CYW43_LINK_DOWN:		return "down";
		case CYW43_LINK_JOIN:		return "joining";
		case CYW43_LINK_NOIP:		return "no address";
		case CYW43_LINK_UP:		return "up";
		case CYW43_LINK_FAIL:		return "failed";
		case CYW43_LINK_NONET:		return "no network";
		case CYW43_LINK_BADAUTH:	return "bad auth";
		default:			return "?";
		}
	}

	uint32_t get_le32(const uint8_t *p)
	{
		return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
	}

	void put_le32(uint8_t *p, uint32_t v)
	{
		p[0] = v;
		p[1] = v >> 8;
		p[2] = v >> 16;
		p[3] = v >> 24;
	}

	/* The firmware's commands to take the radio down and bring it up. cyw43_ioctl()
	 * takes a command shifted left by one, with bit 0 set to write.
	 */
	static const uint32_t WLC_UP = 2;
	static const uint32_t WLC_DOWN = 3;

	/* Read len bytes of the firmware's variable name into val. Return the ioctl's error,
	 * 0 if it worked.
	 */
	int get_var(const char *name, uint8_t *val, size_t len)
	{
		uint8_t buf[64];
		size_t n = strlen(name) + 1;

		memset(buf, 0, sizeof(buf));
		memcpy(buf, name, n);
		int err = cyw43_ioctl(&cyw43_state, CYW43_IOCTL_GET_VAR, n > len ? n : len, buf,
				      CYW43_ITF_STA);
		memcpy(val, buf, len);
		return err;
	}

	/* Write len bytes from val to the firmware's variable name. Return the ioctl's
	 * error, 0 if it worked.
	 */
	int set_var(const char *name, const uint8_t *val, size_t len)
	{
		uint8_t buf[64];
		size_t n = strlen(name) + 1;

		memcpy(buf, name, n);
		memcpy(buf + n, val, len);
		return cyw43_ioctl(&cyw43_state, CYW43_IOCTL_SET_VAR, n + len, buf, CYW43_ITF_STA);
	}

	/* A scan entry, as the callback keeps it */
	struct Found {
		Wifi::Network	net;
		uint8_t		auth;	/* the chip's auth_mode bits, for the console */
		bool		is_new;
		bool		changed;
	};

	class WifiPoller : public Tdl::Poller {
	public:
		WifiPoller(Tdl::KVStore *settings);

		void		request_on(bool on);
		void		set_power_save(bool on);
		void		set_favor_wifi(bool on);
		void		set_aggregation(bool on);
		void		set_country(unsigned int i);
		void		start_scan();
		void		stop_scan();
		void		start_join(const char *ssid, const char *key,
					   Wifi::Security security);
		void		forget(unsigned int i);
		void		queue(uint32_t type, unsigned int data = 0);
		void		radio_report();
		void		radio_power_step(int step);
		void		rejoin();

		Tdl::EventEmitter	m_emitter;
		Tdl::KVStore *		m_settings;
		Wifi::KnownList		m_known;
		bool			m_enabled;	/* as asked */
		bool			m_on;		/* as done */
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

		/* The pages' copy of the scan */
		Wifi::Network		m_view[Wifi::FOUND_MAX];
		uint8_t			m_view_auth[Wifi::FOUND_MAX];
		unsigned int		m_view_count;
		bool			m_listening;

		/* The callback's, under the lock */
		Found			m_scan[Wifi::FOUND_MAX];
		unsigned int		m_scan_count;
		/* Every answer, hidden networks and other access points of one network
		 * included, for the console
		 */
		unsigned int		m_scan_answers;

	protected:
		virtual void	poll();

	private:
		static int	scan_result(void *env, const cyw43_ev_scan_result_t *r);

		void		save_setting(uint32_t key, bool on);
		void		write_country();
		void		write_aggregation();
		void		set_state(Wifi::State state);
		void		set_bars(unsigned int bars);
		void		turn_on();
		void		turn_off();
		void		join_soon();
		void		connect();
		void		fail(const char *error);
		void		copy_scan();
		void		scan_ended();
		void		retry_later();
		void		join_poll();
		void		up_poll();
		void		mark_known();

		bool		m_scan_running;	/* our scan, as the chip runs it */
		bool		m_auto_join;	/* join the best saved network when the scan ends */
		Tdl::TimeStamp	m_rescan;
		unsigned int	m_retries;	/* failures since Wi-Fi came on or last joined */

		char		m_key[Wifi::KEY_MAX + 1];
		bool		m_fallback;	/* tried WPA2 mixed after WPA3/WPA2 */
		Tdl::TimeStamp	m_join_end;
		Tdl::TimeStamp	m_link_error_since;
		int		m_link_error;	/* the NONET or BADAUTH being timed, or 0 */
		/* The link status and the driver's join state the console last showed */
		int		m_shown_link;
		uint32_t	m_shown_join;
		Tdl::TimeStamp	m_next_rssi;
		uint32_t	m_rejoin_ms;
		Tdl::TimeStamp	m_rejoin;
		bool		m_rejoining;

		uint32_t	m_ev_type[EVENT_QUEUE_LEN];
		unsigned int	m_ev_data[EVENT_QUEUE_LEN];
		unsigned int	m_ev_head;
		unsigned int	m_ev_count;
	};

	WifiPoller::WifiPoller(Tdl::KVStore *settings)
		: m_settings(settings), m_enabled(false), m_on(false), m_power_save(false),
		  m_favor_wifi(false), m_aggregation(false), m_country(Wifi::COUNTRY_NONE),
		  m_state(Wifi::State_Off),
		  m_error(""), m_current(), m_has_current(false),
		  m_address(0), m_bars(0), m_view_count(0), m_listening(false), m_scan_count(0),
		  m_scan_answers(0),
		  m_scan_running(false), m_auto_join(false), m_retries(0), m_key(), m_fallback(false),
		  m_link_error(0), m_shown_link(-99), m_shown_join(0),
		  m_rejoin_ms(REJOIN_FIRST_MS), m_rejoining(false), m_ev_head(0),
		  m_ev_count(0)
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
		if (settings->valid() && settings->get(Wifi::SETTING_ON, &b, 1) == 1)
			m_enabled = b;
	}

	void WifiPoller::queue(uint32_t type, unsigned int data)
	{
		if (m_ev_count == EVENT_QUEUE_LEN)
			return;
		m_ev_type[(m_ev_head + m_ev_count) % EVENT_QUEUE_LEN] = type;
		m_ev_data[(m_ev_head + m_ev_count) % EVENT_QUEUE_LEN] = data;
		m_ev_count++;
	}

	void WifiPoller::save_setting(uint32_t key, bool on)
	{
		uint8_t b = on;

		if (m_settings->valid())
			m_settings->set(key, &b, 1);
	}

	void WifiPoller::set_state(Wifi::State state)
	{
		if (state == m_state)
			return;
		m_state = state;
		queue(WIFI_EV_STATE);
	}

	void WifiPoller::set_bars(unsigned int bars)
	{
		if (bars == m_bars)
			return;
		m_bars = bars;
		queue(WIFI_EV_SIGNAL);
	}

	void WifiPoller::request_on(bool on)
	{
		if (on == m_enabled)
			return;
		m_enabled = on;
		save_setting(Wifi::SETTING_ON, on);
	}

	void WifiPoller::set_power_save(bool on)
	{
		if (on == m_power_save)
			return;
		m_power_save = on;
		save_setting(Wifi::SETTING_POWER_SAVE, on);
		if (m_on)
			cyw43_wifi_pm(&cyw43_state, on ? CYW43_DEFAULT_PM : CYW43_NONE_PM);
	}

	void WifiPoller::set_favor_wifi(bool on)
	{
		if (on == m_favor_wifi)
			return;
		m_favor_wifi = on;
		save_setting(Wifi::SETTING_FAVOR_WIFI, on);
	}

	/* Keep the aggregation setting, and give it to the radio if it is on: leave the
	 * network first, which also ends any BlockAck session, then join it again
	 */
	void WifiPoller::set_aggregation(bool on)
	{
		if (on == m_aggregation)
			return;
		m_aggregation = on;
		save_setting(Wifi::SETTING_AGGREGATION, on);
		if (!m_on)
			return;
		if (cyw43_state.wifi_join_state)
			cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
		write_aggregation();
		cyw43_wifi_pm(&cyw43_state, m_power_save ? CYW43_DEFAULT_PM : CYW43_NONE_PM);
		rejoin();
	}

	/* Return the firmware's ampdu_tx, or -1 if it won't say */
	static int read_ampdu_tx()
	{
		uint8_t v[4];

		if (get_var("ampdu_tx", v, sizeof(v)))
			return -1;
		return (int)get_le32(v);
	}

	/* Give the radio the aggregation setting, as the firmware's ampdu_tx. The
	 * firmware takes the write while up without applying it, so if the value it reads
	 * back differs, take the radio down to write it, and up again. Log what it reads
	 * back after each step.
	 */
	void WifiPoller::write_aggregation()
	{
		uint8_t v[4];

		put_le32(v, m_aggregation);
		int err = set_var("ampdu_tx", v, sizeof(v));
		int up = read_ampdu_tx();
		int down = -2, after = -2;

		if (err || up != (int)m_aggregation) {
			uint8_t none[4] = {};

			cyw43_ioctl(&cyw43_state, WLC_DOWN << 1 | 1, sizeof(none), none,
				    CYW43_ITF_STA);
			err = set_var("ampdu_tx", v, sizeof(v));
			down = read_ampdu_tx();
			cyw43_ioctl(&cyw43_state, WLC_UP << 1 | 1, sizeof(none), none,
				    CYW43_ITF_STA);
			after = read_ampdu_tx();
		}
		if (err)
			tlog_alert(LogSub_Wifi, "aggregation %s: error %d",
				   m_aggregation ? "on" : "off", err);
		else
			tlog_info(LogSub_Wifi, "aggregation %s: ampdu_tx %d, then %d down, "
				  "%d up again", m_aggregation ? "on" : "off", up, down, after);
	}

	/* Keep country i, and give it to the radio if it is on: leave the network first,
	 * since the chip may refuse a new country while on one, then join it again
	 */
	void WifiPoller::set_country(unsigned int i)
	{
		if (i >= Wifi::country_count() || i == m_country)
			return;
		m_country = i;
		if (m_settings->valid())
			m_settings->set(Wifi::SETTING_COUNTRY, Wifi::country_code(i), 2);
		if (!m_on)
			return;
		if (cyw43_state.wifi_join_state)
			cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
		write_country();
		rejoin();
	}

	/* Give the radio the country chosen, Worldwide until there is one. Write it as
	 * cyw43_ll_wifi_on() does: revision -1 asks for the country's default table.
	 */
	void WifiPoller::write_country()
	{
		const char *code = Wifi::country_code(m_country);
		uint32_t c = (uint8_t)code[0] | (uint8_t)code[1] << 8;
		uint8_t v[12];

		put_le32(v, c);
		put_le32(v + 4, 0xffffffff);
		put_le32(v + 8, c);

		int err = set_var("country", v, sizeof(v));

		if (err)
			tlog_alert(LogSub_Wifi, "country %.2s: error %d", code, err);
		else
			tlog_info(LogSub_Wifi, "country %.2s", code);
	}

	void WifiPoller::turn_on()
	{
		cyw43_arch_enable_sta_mode();
		write_country();
		write_aggregation();
		cyw43_wifi_pm(&cyw43_state, m_power_save ? CYW43_DEFAULT_PM : CYW43_NONE_PM);
		m_on = true;
		m_error = "";
		set_state(Wifi::State_Idle);
		m_retries = 0;
		m_auto_join = true;
		start_scan();
	}

	void WifiPoller::turn_off()
	{
		cyw43_arch_disable_sta_mode();
		m_on = false;
		m_listening = false;
		m_auto_join = false;
		m_has_current = false;
		m_rejoining = false;
		m_address = 0;
		set_bars(0);
		set_state(Wifi::State_Off);
	}

	/*
	 * Scanning
	 */

	int WifiPoller::scan_result(void *env, const cyw43_ev_scan_result_t *r)
	{
		WifiPoller *w = static_cast<WifiPoller *>(env);
		unsigned int i;

		w->m_scan_answers++;
		/* A hidden network has no SSID to show */
		if (!r->ssid_len || r->ssid_len > Wifi::SSID_MAX)
			return 0;
		for (i = 0; i < w->m_scan_count; i++)
			if (strlen(w->m_scan[i].net.ssid) == r->ssid_len &&
			    !memcmp(w->m_scan[i].net.ssid, r->ssid, r->ssid_len))
				break;
		if (i == w->m_scan_count) {
			if (i == Wifi::FOUND_MAX)
				return 0;
			Found *f = &w->m_scan[i];

			memset(f, 0, sizeof(*f));
			memcpy(f->net.ssid, r->ssid, r->ssid_len);
			f->net.security = r->auth_mode & SCAN_AUTH_ANY ? Wifi::Security_Secured :
								      Wifi::Security_Open;
			f->net.rssi = r->rssi;
			f->net.channel = r->channel;
			f->auth = r->auth_mode;
			f->is_new = true;
			w->m_scan_count++;
			return 0;
		}

		/* Another access point of the same network: keep the strongest */
		Found *f = &w->m_scan[i];

		if (r->rssi > f->net.rssi) {
			f->net.rssi = r->rssi;
			f->net.channel = r->channel;
			f->changed = true;
		}
		return 0;
	}

	void WifiPoller::start_scan()
	{
		cyw43_wifi_scan_options_t opts;

		memset(&opts, 0, sizeof(opts));
		m_view_count = 0;
		m_listening = true;
		if (cyw43_wifi_scan_active(&cyw43_state)) {
			/* The chip finishes the scan it runs first. Keep what that scan has
			 * found so far, and show it all again from the start.
			 */
			tlog_debug(LogSub_Wifi, "scanning, with the scan already running");
			lock();
			for (unsigned int i = 0; i < m_scan_count; i++)
				m_scan[i].is_new = true;
			unlock();
			m_scan_running = true;
			return;
		}
		tlog_debug(LogSub_Wifi, "scanning");
		lock();
		m_scan_count = 0;
		m_scan_answers = 0;
		unlock();

		int err = cyw43_wifi_scan(&cyw43_state, &opts, this, scan_result);

		m_scan_running = !err;
		if (err) {
			tlog_alert(LogSub_Wifi, "scan: error %d", err);
			m_listening = false;
		}
	}

	void WifiPoller::stop_scan()
	{
		m_listening = false;
		m_auto_join = false;
	}

	/* The new and changed entries, into the pages' copy, with their events */
	void WifiPoller::copy_scan()
	{
		unsigned int from = m_view_count;

		lock();
		for (unsigned int i = 0; i < m_scan_count; i++) {
			Found *f = &m_scan[i];

			if (!f->is_new && !f->changed)
				continue;
			if (f->is_new) {
				m_view[m_view_count] = f->net;
				m_view_auth[m_view_count] = f->auth;
				m_view[m_view_count].known = m_known.find(f->net.ssid) >= 0;
				queue(WIFI_EV_FOUND_NEW, m_view_count);
				m_view_count++;
			} else {
				m_view[i].rssi = f->net.rssi;
				m_view[i].channel = f->net.channel;
				queue(WIFI_EV_FOUND_UPDATE, i);
			}
			f->is_new = false;
			f->changed = false;
		}
		unlock();

		/* The new ones on the console, out of the lock */
		for (unsigned int i = from; i < m_view_count; i++)
			tlog_debug(LogSub_Wifi, "  %s: channel %u, %d dBm, %s (auth 0x%02x)",
				   m_view[i].ssid, m_view[i].channel, m_view[i].rssi,
				   m_view[i].security == Wifi::Security_Open ? "open" : "secured",
				   m_view_auth[i]);
	}

	/* Join the saved network the scan found that KnownList::choose() picks: the one
	 * joined last, else the strongest
	 */
	void WifiPoller::scan_ended()
	{
		m_auto_join = false;
		if (m_state != Wifi::State_Idle && m_state != Wifi::State_Failed)
			return;

		int best = m_known.choose(m_view, m_view_count);

		if (best < 0) {
			tlog_info(LogSub_Wifi, "no saved network found");
			retry_later();
			return;
		}

		int k = m_known.find(m_view[best].ssid);
		char key[Wifi::KEY_MAX + 1];

		strcpy(key, m_known.key(k));
		start_join(m_view[best].ssid, key, m_view[best].security);
	}

	/*
	 * Joining
	 */

	void WifiPoller::start_join(const char *ssid, const char *key, Wifi::Security security)
	{
		m_auto_join = false;
		m_rejoining = false;
		m_rejoin_ms = REJOIN_FIRST_MS;
		m_error = "";
		m_address = 0;
		memset(&m_current, 0, sizeof(m_current));
		strncpy(m_current.ssid, ssid, Wifi::SSID_MAX);
		m_current.security = security;
		m_current.known = m_known.find(ssid) >= 0;
		m_has_current = true;
		strncpy(m_key, key, Wifi::KEY_MAX);
		m_key[Wifi::KEY_MAX] = 0;
		m_fallback = false;
		set_bars(0);
		join_soon();
	}

	/* Join m_current. If the driver is on a network or still joining one, leave it, and
	 * let the poll join LEAVE_MS later.
	 */
	void WifiPoller::join_soon()
	{
		if (!cyw43_state.wifi_join_state) {
			connect();
			return;
		}
		cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
		m_rejoining = true;
		m_rejoin = Tdl::TimeStamp::timeout_ms(LEAVE_MS);
		set_state(Wifi::State_Joining);
	}

	/* Ask the driver to join m_current, with the network left */
	void WifiPoller::connect()
	{
		uint32_t auth = CYW43_AUTH_OPEN;

		if (m_current.security == Wifi::Security_Secured)
			auth = m_fallback ? CYW43_AUTH_WPA2_MIXED_PSK :
					    CYW43_AUTH_WPA3_WPA2_AES_PSK;
		tlog_info(LogSub_Wifi, "joining %s: %s", m_current.ssid,
			  auth == CYW43_AUTH_OPEN ? "open" :
			  m_fallback ? "WPA2, AES or TKIP" : "WPA3 or WPA2, AES");

		int err = cyw43_arch_wifi_connect_async(m_current.ssid,
							auth == CYW43_AUTH_OPEN ? nullptr : m_key,
							auth);

		m_link_error = 0;
		m_shown_link = -99;
		m_join_end = Tdl::TimeStamp::timeout_ms(JOIN_TIMEOUT_MS);
		if (err) {
			tlog_alert(LogSub_Wifi, "join: error %d", err);
			fail("Couldn't join");
			return;
		}
		set_state(Wifi::State_Joining);
	}

	void WifiPoller::fail(const char *error)
	{
		tlog_alert(LogSub_Wifi, "%s: %s", m_current.ssid, error);
		m_error = error;
		if (cyw43_state.wifi_join_state)
			cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
		set_bars(0);
		set_state(Wifi::State_Failed);
		retry_later();
	}

	/* Called after a scan that found no saved network, or a join that failed */
	void WifiPoller::retry_later()
	{
		uint32_t ms = m_retries * RETRY_STEP_MS;

		if (ms >= RETRY_MAX_MS)
			ms = RETRY_MAX_MS;
		else
			m_retries++;
		m_rescan = Tdl::TimeStamp::timeout_ms(ms);
		tlog_info(LogSub_Wifi, "next scan in %lu s", (unsigned long)(ms / 1000));
	}

	void WifiPoller::join_poll()
	{
		int link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);

		if (link != m_shown_link || cyw43_state.wifi_join_state != m_shown_join) {
			m_shown_link = link;
			m_shown_join = cyw43_state.wifi_join_state;
			tlog_debug(LogSub_Wifi, "link: %s, join state 0x%04lx", link_name(link),
				   (unsigned long)m_shown_join);
		}
		switch (link) {
		case CYW43_LINK_JOIN:
			/* The driver's join runs: scan, auth, keys. It tries again by itself
			 * after a bad auth, so the error's time goes on.
			 */
			break;
		case CYW43_LINK_NOIP:
			m_link_error = 0;
			set_state(Wifi::State_NoAddress);
			break;
		case CYW43_LINK_UP: {
			int32_t rssi = 0;

			cyw43_arch_lwip_begin();
			m_address = netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA])->addr;
			cyw43_arch_lwip_end();
			cyw43_wifi_get_rssi(&cyw43_state, &rssi);
			m_current.rssi = rssi;
			m_known.save(m_current.ssid, m_key, m_current.security);
			m_current.known = true;
			mark_known();
			queue(WIFI_EV_KNOWN);
			set_bars(Wifi::bars_for(rssi));
			m_next_rssi = Tdl::TimeStamp::timeout_ms(RSSI_MS);
			m_rejoin_ms = REJOIN_FIRST_MS;
			m_retries = 0;
			set_state(Wifi::State_Up);
			tlog_info(LogSub_Wifi, "up on %s: %lu.%lu.%lu.%lu, %ld dBm", m_current.ssid,
				  (unsigned long)(m_address & 0xff),
				  (unsigned long)(m_address >> 8 & 0xff),
				  (unsigned long)(m_address >> 16 & 0xff),
				  (unsigned long)(m_address >> 24), (long)rssi);
			return;
		}
		case CYW43_LINK_FAIL:
			fail("Couldn't join");
			return;
		case CYW43_LINK_DOWN:
		case CYW43_LINK_NONET:
		case CYW43_LINK_BADAUTH:
			if (m_link_error != link) {
				m_link_error = link;
				m_link_error_since = Tdl::TimeStamp::timeout_ms(LINK_ERROR_MS);
			} else if (m_link_error_since.reached()) {
				if (m_current.security == Wifi::Security_Secured && !m_fallback) {
					m_fallback = true;
					join_soon();
					return;
				}
				fail(link == CYW43_LINK_NONET ? "Not found" :
				     link == CYW43_LINK_BADAUTH ? "Wrong key" : "Dropped");
				return;
			}
			break;
		default:
			break;
		}
		if (m_join_end.reached())
			fail(m_state == Wifi::State_NoAddress ? "No address" : "No answer");
	}

	/* On a network: read the RSSI now and then, and join again if the link drops */
	void WifiPoller::up_poll()
	{
		int link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);

		if (link != CYW43_LINK_UP) {
			tlog_info(LogSub_Wifi, "link lost (%s): joining again in %lu ms",
				  link_name(link), (unsigned long)m_rejoin_ms);
			/* Leave now: the chip's DISASSOC comes before the next join */
			cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
			m_address = 0;
			set_bars(0);
			m_rejoin = Tdl::TimeStamp::timeout_ms(m_rejoin_ms);
			m_rejoining = true;
			m_rejoin_ms *= 2;
			if (m_rejoin_ms > REJOIN_MAX_MS)
				m_rejoin_ms = REJOIN_MAX_MS;
			set_state(Wifi::State_Joining);
			return;
		}
		if (!m_next_rssi.reached())
			return;
		m_next_rssi = Tdl::TimeStamp::timeout_ms(RSSI_MS);

		int32_t rssi;

		if (!cyw43_wifi_get_rssi(&cyw43_state, &rssi)) {
			m_current.rssi = rssi;
			set_bars(Wifi::bars_for(rssi));
		}
	}

	/* The saved list changed: the scan's marks follow */
	void WifiPoller::mark_known()
	{
		for (unsigned int i = 0; i < m_view_count; i++) {
			bool known = m_known.find(m_view[i].ssid) >= 0;

			if (known != m_view[i].known) {
				m_view[i].known = known;
				queue(WIFI_EV_FOUND_UPDATE, i);
			}
		}
		if (m_has_current)
			m_current.known = m_known.find(m_current.ssid) >= 0;
	}

	void WifiPoller::forget(unsigned int i)
	{
		m_known.forget(i);
		mark_known();
		queue(WIFI_EV_KNOWN);
	}

	/*
	 * Need a decision on UI: the radio's country and transmit power, from the console
	 */

	void WifiPoller::radio_report()
	{
		uint8_t v[16];
		int32_t rssi;

		if (!m_on) {
			tlog_info(LogSub_Wifi, "Wi-Fi is off");
			return;
		}
		if (get_var("country", v, 12) == 0)
			tlog_info(LogSub_Wifi, "country %.2s, revision %ld, table %.2s",
				  (const char *)v, (long)(int32_t)get_le32(v + 4),
				  (const char *)v + 8);
		else
			tlog_info(LogSub_Wifi, "country: error");
		if (get_var("qtxpower", v, 4) == 0) {
			uint32_t q = get_le32(v);

			tlog_info(LogSub_Wifi, "transmit power limit asked for: "
				  "%lu.%02lu dBm (%lu qdBm)%s", (unsigned long)(q & 0x7fffffff) / 4,
				  (unsigned long)(q & 3) * 25, (unsigned long)(q & 0x7fffffff),
				  q & 0x80000000 ? ", override" : "");
		} else {
			tlog_info(LogSub_Wifi, "qtxpower: error");
		}
		/* Log the firmware's power targets for the current channel as bytes, if it
		 * has the variable. We haven't confirmed their layout.
		 */
		memset(v, 0, sizeof(v));
		if (get_var("txpwr_target_max", v, 12) == 0) {
			char hex[12 * 3 + 1];

			for (unsigned int i = 0; i < 12; i++)
				snprintf(hex + i * 3, 4, " %02x", v[i]);
			tlog_info(LogSub_Wifi, "txpwr_target_max:%s", hex);
		}
		if (get_var("ampdu_tx", v, 4) == 0)
			tlog_info(LogSub_Wifi, "ampdu_tx %lu", (unsigned long)get_le32(v));
		else
			tlog_info(LogSub_Wifi, "ampdu_tx: error");
		if (get_var("btc_mode", v, 4) == 0)
			tlog_info(LogSub_Wifi, "Bluetooth coexistence mode %lu",
				  (unsigned long)get_le32(v));
		else
			tlog_info(LogSub_Wifi, "btc_mode: error");
		if (cyw43_wifi_get_rssi(&cyw43_state, &rssi) == 0)
			tlog_info(LogSub_Wifi, "RSSI %ld dBm", (long)rssi);
	}

	void WifiPoller::radio_power_step(int step)
	{
		uint8_t v[4];
		int q = QTXPOWER_NONE;

		if (!m_on) {
			tlog_info(LogSub_Wifi, "Wi-Fi is off");
			return;
		}
		if (step && get_var("qtxpower", v, 4) == 0)
			q = (int)(get_le32(v) & 0x7fffffff) + step;
		if (q < 0)
			q = 0;
		if (q > QTXPOWER_NONE)
			q = QTXPOWER_NONE;
		put_le32(v, q);

		int err = set_var("qtxpower", v, 4);

		if (err)
			tlog_info(LogSub_Wifi, "setting qtxpower: error %d", err);
		radio_report();
	}

	/* Join the current network again, after the radio left it to change a setting */
	void WifiPoller::rejoin()
	{
		if (m_has_current) {
			/* Copy them, since start_join() writes over m_current and m_key */
			Wifi::Network net = m_current;
			char key[Wifi::KEY_MAX + 1];

			strcpy(key, m_key);
			start_join(net.ssid, key, net.security);
		}
	}

	void WifiPoller::poll()
	{
		if (m_enabled != m_on) {
			if (m_enabled)
				turn_on();
			else
				turn_off();
		}
		if (m_on) {
			if (m_scan_running) {
				if (m_listening)
					copy_scan();
				if (!cyw43_wifi_scan_active(&cyw43_state)) {
					m_scan_running = false;
					if (m_listening) {
						m_listening = false;
						tlog_debug(LogSub_Wifi, "scan done: %u networks, "
							   "from %u answers", m_view_count,
							   m_scan_answers);
						queue(WIFI_EV_SCAN_DONE);
					}
					scan_ended();
				}
			}
			switch (m_state) {
			case Wifi::State_Joining:
				if (m_rejoining) {
					if (m_rejoin.reached()) {
						m_rejoining = false;
						connect();
					}
					break;
				}
				join_poll();
				break;
			case Wifi::State_NoAddress:
				join_poll();
				break;
			case Wifi::State_Up:
				up_poll();
				break;
			case Wifi::State_Idle:
			case Wifi::State_Failed:
				/* Look for a saved network now and then */
				if (m_known.count() && !m_scan_running && m_rescan.reached()) {
					m_auto_join = true;
					start_scan();
				}
				break;
			default:
				break;
			}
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

}

static WifiPoller *s_wifi;

bool Wifi::init(Tdl::PollLoop *loop, Tdl::KVStore *settings)
{
	if (s_wifi)
		return true;
	if (!cyw43_up())
		return false;
	s_wifi = new WifiPoller(settings);
	s_wifi->attach(loop);
	return true;
}

void Wifi::set_event_target(Tdl::EventReceiver *target)
{
	if (s_wifi)
		s_wifi->m_emitter.set_target(target);
}

void Wifi::set_enabled(bool on)
{
	if (s_wifi)
		s_wifi->request_on(on);
}

bool Wifi::enabled()
{
	return s_wifi && s_wifi->m_enabled;
}

void Wifi::set_power_save(bool on)
{
	if (s_wifi)
		s_wifi->set_power_save(on);
}

bool Wifi::power_save()
{
	return s_wifi && s_wifi->m_power_save;
}

void Wifi::set_favor_wifi(bool on)
{
	if (s_wifi)
		s_wifi->set_favor_wifi(on);
}

bool Wifi::favor_wifi()
{
	return s_wifi && s_wifi->m_favor_wifi;
}

void Wifi::set_aggregation(bool on)
{
	if (s_wifi)
		s_wifi->set_aggregation(on);
}

bool Wifi::aggregation()
{
	return s_wifi && s_wifi->m_aggregation;
}

unsigned int Wifi::country()
{
	return s_wifi ? s_wifi->m_country : COUNTRY_NONE;
}

void Wifi::set_country(unsigned int i)
{
	if (s_wifi)
		s_wifi->set_country(i);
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
	return cyw43_state.mac;
}

void Wifi::scan_start()
{
	if (s_wifi && s_wifi->m_on)
		s_wifi->start_scan();
}

void Wifi::scan_stop()
{
	if (s_wifi)
		s_wifi->stop_scan();
}

bool Wifi::scanning()
{
	return s_wifi && s_wifi->m_listening;
}

unsigned int Wifi::found_count()
{
	return s_wifi ? s_wifi->m_view_count : 0;
}

const Wifi::Network *Wifi::found_info(unsigned int i)
{
	if (!s_wifi || i >= s_wifi->m_view_count)
		return nullptr;
	return &s_wifi->m_view[i];
}

void Wifi::join(const char *ssid, const char *key, Security security)
{
	if (s_wifi && s_wifi->m_on)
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
	if (s_wifi && i < s_wifi->m_known.count())
		s_wifi->forget(i);
}

void Wifi::join_known(unsigned int i)
{
	const Network *n = s_wifi ? s_wifi->m_known.info(i) : nullptr;

	if (n && s_wifi->m_on) {
		/* Copies: saving the network again moves the list */
		Network net = *n;
		char key[KEY_MAX + 1];

		strcpy(key, s_wifi->m_known.key(i));
		s_wifi->start_join(net.ssid, key, net.security);
	}
}

void Wifi::radio_report()
{
	if (s_wifi)
		s_wifi->radio_report();
}

void Wifi::radio_power_step(int step)
{
	if (s_wifi)
		s_wifi->radio_power_step(step);
}
