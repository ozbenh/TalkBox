/*
 * The Mac SE's ADB: the PIC1654S modem and the ROM's policy (adb_se.h)
 *
 * In instructions T of the modem (2.170 us).
 */
#include <cstring>

#include "adb_se.h"

#define PS_PER_S		1000000000000ull

/* Sending ($1A0 Talk/Reset/Flush, $164 Listen, $09F the bits) */
#define ATTENTION		365
#define ATTENTION_LISTEN	366
#define SYNC			30
#define LOW_1			16
#define HIGH_1			31
#define LOW_0			30
#define HIGH_0			16
#define STOP			31
#define RESET_LOW		1826

/* After the stop bit's release: the SRQ ($1BD, $174), then the reply's
 * start bit ($1C6), or Listen's data ($0BC, $176)
 */
#define SRQ_AT			6
#define SRQ_PERIOD		6
#define SRQ_SAMPLES		26	/* the first one included */
#define WINDOW_AT		16	/* from the release */
#define WINDOW_AT_SRQ		10	/* from the SRQ's end seen */
#define WINDOW_AT_SRQ_LONG	12	/* from the last SRQ sample, still low */
#define WINDOW_PERIOD		5
#define WINDOW_SAMPLES		26
#define LISTEN_AT		74
#define LISTEN_AT_SRQ		95
#define LISTEN_AT_SRQ_LONG	97
#define LISTEN_START_LOW	17
#define LISTEN_START_HIGH	30

/*
 * The bit decoder ($0C5-$136), from the sample x that saw a bit's fall:
 * a low chain samples at x + a + 2i, i < 20, where a is 5 for the start
 * bit, 8 for the first data bit, 10 for the first bit of the next bytes,
 * 7 for the others. L low samples before the first high; then a high
 * chain samples at x + a + 2L + 3 + 2m. A fall seen at m <= L + 2 makes a
 * 0, later a 1; high through m = L + 16 ends the frame. 20 low samples
 * flag a timeout and make a 0 at once; the next bit's chain starts as if
 * it had fallen at x + a + 40.
 */
#define RX_A_START		5
#define RX_A_FIRST		8
#define RX_A_BYTE		10
#define RX_A_BIT		7
#define RX_PERIOD		2
#define RX_LOW_SAMPLES		20
#define RX_HIGH_AT		3
#define RX_ONE_FROM		2	/* m > L + 2: a 1 */
#define RX_END			16	/* high through m = L + 16 */
#define RX_LONG_NEXT		40
#define RX_8TH			8	/* $1EC: the 8th byte's last fall to the end */
/* The decision to the end of the transaction */
#define RX_DONE			10
#define TX_DONE			4

AdbHostSe::AdbHostSe(AdbBus *bus, const char *name)
	: AdbHost(bus, name), m_sim(bus->sim()), m_timer(bus->sim(), this), m_state(IDLE)
{
}

uint64_t AdbHostSe::now_cycle() const
{
	unsigned __int128 n = (unsigned __int128)m_sim->now() * CLOCK_HZ;
	return (uint64_t)((n + PS_PER_S - 1) / PS_PER_S);
}

Sim::time_ps_t AdbHostSe::time_of(uint64_t c) const
{
	return (Sim::time_ps_t)((unsigned __int128)c * PS_PER_S / CLOCK_HZ);
}

void AdbHostSe::at(uint64_t c, State s)
{
	m_state = s;
	m_c = c;
	m_timer.start(time_of(c), Sim::Timer::DRIVE);
}

void AdbHostSe::sample_at(uint64_t c, State s)
{
	m_state = s;
	m_c = c;
	m_timer.start(time_of(c), Sim::Timer::READ);
}

void AdbHostSe::add_edge(uint64_t c, bool low)
{
	TDL_ASSERT(m_tx_count < MAX_EDGES);
	m_tx[m_tx_count++] = { c, low };
}

/* bits of v, most significant first, from cycle c: the cycle after */
uint64_t AdbHostSe::add_bits(uint64_t c, uint8_t v, unsigned int bits)
{
	for (int i = bits - 1; i >= 0; i--) {
		bool one = (v >> i) & 1;
		add_edge(c, true);
		add_edge(c + (one ? LOW_1 : LOW_0), false);
		c += one ? LOW_1 + HIGH_1 : LOW_0 + HIGH_0;
	}
	return c;
}

void AdbHostSe::play(After after)
{
	m_after = after;
	m_tx_next = 0;
	at(m_tx[0].c, TX);
}

/* $1A2: the line low, then the modem restarts */
void AdbHostSe::reset()
{
	TDL_ASSERT(m_state == IDLE);
	memset(&m_result, 0, sizeof(m_result));
	m_cmd = 0;
	m_bus_reset = true;
	m_srq = m_timeout = false;
	m_len = 0;

	uint64_t c = now_cycle();
	m_tx_count = 0;
	add_edge(c, true);
	add_edge(c + RESET_LOW, false);
	m_done_c = c + RESET_LOW + TX_DONE;
	play(AFTER_DONE);
}

void AdbHostSe::command(uint8_t cmd, const uint8_t *data, unsigned int len)
{
	TDL_ASSERT(m_state == IDLE);
	if ((cmd & 0x0f) == 0x00) {
		/* SendReset: the modem's reset */
		reset();
		return;
	}
	memset(&m_result, 0, sizeof(m_result));
	m_cmd = cmd;
	m_bus_reset = false;
	m_srq = m_timeout = m_srq_long = false;
	m_len = 0;
	if (is_listen(cmd)) {
		TDL_ASSERT(len >= 2 && len <= 8);
		memcpy(m_listen, data, len);
		m_listen_len = len;
	}

	uint64_t c = now_cycle();
	m_tx_count = 0;
	add_edge(c, true);
	c += is_listen(cmd) ? ATTENTION_LISTEN : ATTENTION;
	add_edge(c, false);
	c = add_bits(c + SYNC, cmd, 8);
	add_edge(c, true);
	add_edge(c + STOP, false);
	play(AFTER_COMMAND);
}

/* The line is high after the stop bit (srq: after an SRQ, seen at c) */
void AdbHostSe::after_rise(uint64_t c, bool srq)
{
	if (is_listen(m_cmd)) {
		uint64_t s = c + (!srq ? LISTEN_AT : m_srq_long ? LISTEN_AT_SRQ_LONG : LISTEN_AT_SRQ);
		m_tx_count = 0;
		add_edge(s, true);
		add_edge(s + LISTEN_START_LOW, false);
		s += LISTEN_START_LOW + LISTEN_START_HIGH;
		for (unsigned int i = 0; i < m_listen_len; i++)
			s = add_bits(s, m_listen[i], 8);
		add_edge(s, true);
		add_edge(s + STOP, false);
		m_done_c = s + STOP + TX_DONE;
		play(AFTER_DONE);
		return;
	}
	if (!is_talk(m_cmd)) {
		/* Flush: nothing to wait for. From the SRQ sample that saw
		 * the line high (c is the release, before it)
		 */
		at(m_c + TX_DONE, FINISHING);
		return;
	}
	m_count = 0;
	sample_at(c + (!srq ? WINDOW_AT : m_srq_long ? WINDOW_AT_SRQ_LONG : WINDOW_AT_SRQ),
		  WINDOW);
}

void AdbHostSe::expired(Sim::Timer *timer)
{
	bool high = bus()->level();

	switch (m_state) {
	case IDLE:
		return;

	case TX:
		pull(m_tx[m_tx_next].low);
		if (++m_tx_next < m_tx_count) {
			at(m_tx[m_tx_next].c, TX);
			return;
		}
		if (m_after == AFTER_DONE) {
			at(m_done_c, FINISHING);
			return;
		}
		m_release = m_tx[m_tx_count - 1].c;
		sample_at(m_release + SRQ_AT, SRQ_SAMPLE);
		return;

	case FINISHING:
		finish();
		return;

	case SRQ_SAMPLE:
		if (high) {
			after_rise(m_release, false);
			return;
		}
		m_srq = true;
		m_count = 0;
		sample_at(m_c + SRQ_PERIOD, SRQ_WAIT);
		return;

	case SRQ_WAIT:
		if (high) {
			after_rise(m_c, true);
			return;
		}
		/* Still low after 26 samples in all: it carries on anyway */
		if (++m_count == SRQ_SAMPLES - 1) {
			m_srq_long = true;
			after_rise(m_c, true);
			return;
		}
		sample_at(m_c + SRQ_PERIOD, SRQ_WAIT);
		return;

	case WINDOW:
		if (!high) {
			/* The start bit's fall */
			m_start = true;
			m_acc = 0;
			m_bits = 0;
			low_chain(m_c, RX_A_START);
			return;
		}
		if (++m_count == WINDOW_SAMPLES) {
			m_timeout = true;
			at(m_c + RX_DONE, FINISHING);
			return;
		}
		sample_at(m_c + WINDOW_PERIOD, WINDOW);
		return;

	case BIT_LOW:
		if (high) {
			/* L low samples; the high chain */
			m_high = 0;
			sample_at(m_x + m_a + RX_PERIOD * m_low + RX_HIGH_AT, BIT_HIGH);
			return;
		}
		if (++m_low == RX_LOW_SAMPLES) {
			/* A long low: a timeout, and a 0 at once */
			m_timeout = true;
			bit(false, m_x + m_a + RX_LONG_NEXT);
			return;
		}
		sample_at(m_x + m_a + RX_PERIOD * m_low, BIT_LOW);
		return;

	case BIT_HIGH:
		if (!high) {
			bit(m_high > m_low + RX_ONE_FROM, m_c);
			return;
		}
		/* High for long: the frame is over (the last low was the stop
		 * bit)
		 */
		if (m_high == m_low + RX_END) {
			at(m_c + RX_DONE, FINISHING);
			return;
		}
		m_high++;
		sample_at(m_c + RX_PERIOD, BIT_HIGH);
		return;
	}
}

/* The low chain of a bit that fell at sample x */
void AdbHostSe::low_chain(uint64_t x, unsigned int a)
{
	m_x = x;
	m_a = a;
	m_low = 0;
	sample_at(x + a, BIT_LOW);
}

/* A bit, and where the next one fell */
void AdbHostSe::bit(bool one, uint64_t x)
{
	unsigned int a;

	if (m_start) {
		m_start = false;
		a = RX_A_FIRST;
	} else {
		m_acc = (uint8_t)((m_acc << 1) | one);
		a = RX_A_BIT;
		if (++m_bits == 8) {
			m_data[m_len++] = m_acc;
			m_acc = 0;
			m_bits = 0;
			a = RX_A_BYTE;
			/* $1EC: no more than 8 */
			if (m_len == 8) {
				at(x + RX_8TH, FINISHING);
				return;
			}
		}
	}
	low_chain(x, a);
}

void AdbHostSe::finish()
{
	m_timer.cancel();
	m_state = IDLE;

	/* $13A: a reply of 1 byte is a timeout */
	if (m_len == 1)
		m_timeout = true;
	m_result.len = m_len;
	memcpy(m_result.data, m_data, m_len);
	/* SRQs during a Listen or a Flush are lost ($187, $151) */
	m_result.srq = m_srq && is_talk(m_cmd) && !m_bus_reset;
	m_result.status = m_timeout && is_talk(m_cmd) ? Result::NO_REPLY : Result::OK;
	if (m_result.status == Result::NO_REPLY)
		m_result.len = 0;
	done(m_bus_reset ? 0 : m_cmd, &m_result);
}

/*
 * The controller: the modem's autopoll, the ROM's SRQ policy
 */

/* From the end of a transaction to the autopoll's attention */
#define AUTOPOLL_DELAY		3723
/* Between transactions the 68k sends: its interrupt and the modem's
 * handshake (about 0.9 ms), not measured
 */
#define GAP			Sim::ms(1)
SeController::SeController(AdbBus *bus, const char *name)
	: m_host(bus, name), m_timer(bus->sim(), this), m_step(IDLE),
	  m_autopoll(false), m_saved(false), m_talk(0), m_devices(0), m_table_count(0),
	  m_polling(false), m_poll_index(0), m_srq_pending(false),
	  m_mac_pending(false), m_mac_reset(false)
{
	m_host.set_client(this);
}

void SeController::next(Sim::time_ps_t at)
{
	if (m_mac_pending || m_polling) {
		m_timer.start(at + GAP);
		return;
	}
	if (m_saved)
		m_timer.start(at + m_host.time_of(AUTOPOLL_DELAY));
}

void SeController::expired(Sim::Timer *timer)
{
	if (m_host.busy())
		return;

	/* The ROM doesn't serve its queue while it polls after an SRQ */
	if (m_polling) {
		m_step = SRQ_POLL;
		m_stats.polls++;
		m_host.talk(m_table[m_poll_index], 0);
		return;
	}
	if (m_mac_pending) {
		m_mac_pending = false;
		m_step = MAC;
		if (m_mac_reset) {
			m_host.reset();
			return;
		}
		m_host.command(m_mac_cmd, m_mac_data, m_mac_len);
		return;
	}
	if (m_saved) {
		m_step = AUTOPOLL;
		m_stats.polls++;
		m_host.command(m_talk, nullptr, 0);
	}
}

/* The ROM's poll after an SRQ: Talk R0 to each entry from the first */
void SeController::srq_start()
{
	m_srq_pending = false;
	m_poll_index = 0;
	m_polling = m_table_count != 0;
}

/* What autopoll repeats after a command at addr ($4037D2) */
void SeController::target(unsigned int addr)
{
	if (!((m_devices >> addr) & 1))
		addr = 3;
	m_talk = AdbHost::talk_cmd(addr, 0);
	m_saved = true;
}

void SeController::done(AdbHost *host, uint8_t cmd, const AdbHost::Result *r)
{
	Sim::time_ps_t now = m_host.bus()->sim()->now();
	bool data = r->status == AdbHost::Result::OK && r->len >= 2 && AdbHost::is_talk(cmd);
	Step step = m_step;

	if (r->status == AdbHost::Result::ERROR) {
		m_stats.errors++;
		m_stats.last_error = r->error;
	}
	if (r->srq)
		m_stats.srqs++;
	m_step = IDLE;

	switch (step) {
	case IDLE:
		return;

	case MAC:
		/* The modem restarted: nothing to repeat */
		if (m_mac_reset)
			m_saved = false;
		else
			target(cmd >> 4);
		if (r->srq && m_autopoll && !m_polling)
			srq_start();
		next(now);
		if (m_client)
			m_client->command_done(m_mac_reset ? 0 : cmd, r);
		return;

	case AUTOPOLL:
		if (data && m_client)
			m_client->report(cmd >> 4, r->data, r->len);
		if (r->srq && m_autopoll)
			srq_start();
		next(now);
		return;

	case SRQ_POLL:
		if (r->srq)
			m_srq_pending = true;
		if (data && m_client)
			m_client->report(cmd >> 4, r->data, r->len);
		/* No data: the next entry ($403722) */
		if (!data && ++m_poll_index < m_table_count) {
			next(now);
			return;
		}
		/* Data, or the table's end ($40370A): again if an SRQ is
		 * pending, else autopoll goes on with the last one asked
		 */
		if (m_srq_pending) {
			srq_start();
		} else {
			m_polling = false;
			target(cmd >> 4);
		}
		next(now);
		return;
	}
}

void SeController::reset()
{
	TDL_ASSERT(!busy());
	m_mac_reset = true;
	m_mac_pending = true;
	m_polling = false;
	if (!m_host.busy())
		m_timer.start_in(GAP);
}

void SeController::command(uint8_t cmd, const uint8_t *data, unsigned int len)
{
	TDL_ASSERT(!busy() && len <= 8);
	m_mac_reset = false;
	m_mac_cmd = cmd;
	memcpy(m_mac_data, data, len);
	m_mac_len = len;
	m_mac_pending = true;
	if (!m_host.busy() && m_step == IDLE)
		m_timer.start_in(GAP);
}

/* The ROM's init ends by autopolling Talk R0 at address 3 */
void SeController::set_autopoll(bool on)
{
	m_autopoll = on;
	if (on) {
		m_talk = AdbHost::talk_cmd(3, 0);
		m_saved = true;
		if (!m_host.busy() && m_step == IDLE && !m_mac_pending)
			next(m_host.bus()->sim()->now());
	} else {
		m_saved = false;
		m_polling = false;
	}
}

void SeController::set_devices(const uint8_t *table, unsigned int count)
{
	m_devices = 0;
	m_table_count = 0;
	for (unsigned int i = 0; i < count && i < 16; i++) {
		m_table[m_table_count++] = table[i] & 15;
		m_devices |= 1u << (table[i] & 15);
	}
}
