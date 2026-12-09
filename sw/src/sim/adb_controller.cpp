/*
 * The Mac's ADB controller: Apple's documented behaviour (adb_controller.h)
 */
#include <cstring>

#include "adb_controller.h"

/* Autopolling: the last Talk R0 again every 11 ms */
#define POLL_PERIOD		Sim::ms(11)
/* Between transactions that follow each other (SRQ search, Mac OS's) */
#define GAP			Sim::us(300)

SpecController::SpecController(AdbBus *bus, const char *name)
	: m_host(bus, name), m_timer(bus->sim(), this),
	  m_mac_pending(false), m_mac_running(false), m_mac_reset(false),
	  m_autopoll(false), m_devices(0), m_active(2), m_searching(false)
{
	m_host.set_client(this);
}

void SpecController::reset()
{
	TDL_ASSERT(!busy());
	m_searching = false;
	m_mac_reset = true;
	m_mac_pending = true;
	if (!m_host.busy())
		next();
}

void SpecController::command(uint8_t cmd, const uint8_t *data, unsigned int len)
{
	TDL_ASSERT(!busy() && len <= 8);
	m_mac_reset = false;
	m_mac_cmd = cmd;
	memcpy(m_mac_data, data, len);
	m_mac_len = len;
	m_mac_pending = true;
	/* Mac OS's commands go first, a gap after whatever is on the bus */
	if (!m_host.busy())
		m_timer.start_in(GAP);
}

void SpecController::set_autopoll(bool on)
{
	m_autopoll = on;
	if (on && !m_host.busy() && !m_timer.running())
		m_timer.start_in(POLL_PERIOD);
}

void SpecController::set_devices(const uint8_t *table, unsigned int count)
{
	uint16_t mask = 0;

	for (unsigned int i = 0; i < count; i++)
		mask |= 1u << (table[i] & 15);
	m_devices = mask & 0xfffe;
	if (!(m_devices & (1u << m_active)))
		m_active = next_listed(0);
}

/* The next listed address after from, 0 if none */
unsigned int SpecController::next_listed(unsigned int from) const
{
	for (unsigned int i = 1; i < 16; i++) {
		unsigned int a = (from + i) & 15;
		if (m_devices & (1u << a))
			return a;
	}
	return 0;
}

void SpecController::expired(Sim::Timer *timer)
{
	if (!m_host.busy())
		next();
}

/* The bus is free: Mac OS's command, else a poll */
void SpecController::next()
{
	m_timer.cancel();
	if (m_mac_pending) {
		m_mac_pending = false;
		m_mac_running = true;
		if (m_mac_reset)
			m_host.reset();
		else
			m_host.command(m_mac_cmd, m_mac_data, m_mac_len);
		return;
	}
	if (!m_autopoll || !m_active)
		return;
	m_stats.polls++;
	m_host.talk(m_searching ? m_search : m_active, 0);
}

void SpecController::done(AdbHost *host, uint8_t cmd, const AdbHost::Result *r)
{
	if (r->status == AdbHost::Result::ERROR) {
		m_stats.errors++;
		m_stats.last_error = r->error;
	}

	if (m_mac_running) {
		m_mac_running = false;
		/* Autopoll repeats Mac OS's last Talk, as a Talk R0 */
		unsigned int addr = cmd >> 4;
		if (!m_mac_reset && AdbHost::is_talk(cmd) && (m_devices & (1u << addr)))
			m_active = addr;
		if (m_client)
			m_client->command_done(cmd, r);
	} else if (AdbHost::is_talk(cmd)) {
		unsigned int addr = cmd >> 4;
		bool reply = r->status == AdbHost::Result::OK && r->len >= 2;

		if (reply) {
			if (m_client)
				m_client->report(addr, r->data, r->len);
			if (m_searching) {
				m_active = addr;
				m_searching = false;
			}
		} else if (m_searching) {
			/* The next one, unless all have been asked */
			unsigned int a = next_listed(m_search);
			if (a == m_active)
				a = next_listed(a);
			if (++m_searched >= 15 || !a || a == m_active)
				m_searching = false;
			else
				m_search = a;
		}
		if (r->srq) {
			m_stats.srqs++;
			/* Someone else has data: ask the others in turn */
			if (!m_searching) {
				unsigned int a = next_listed(m_active);
				if (a && a != m_active) {
					m_search = a;
					m_searched = 0;
					m_searching = true;
				}
			}
		}
	}

	if (m_mac_pending || m_searching)
		m_timer.start_in(GAP);
	else if (m_autopoll)
		m_timer.start_in(POLL_PERIOD);
}
