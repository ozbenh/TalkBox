/*
 * The Mac's side of the ADB line: the spec transceiver (adb_host.h)
 */
#include <cstring>

#include "adb_host.h"

/*
 * Apple's specification. Where it says nothing (when to look for an
 * SRQ, how long the host waits before its Listen data, when a reply is
 * over), the values are this model's: the SRQ is looked for 5 us after
 * the release, Listen data starts at 200 us like a device's reply, and
 * 150 us of high ends a reply (a device's longest high, a 1 at +30 %, is
 * about 85 us).
 */
const AdbHostTiming ADB_HOST_SPEC = {
	"spec",
	Sim::us(800), Sim::us(65), Sim::us(100), Sim::us(65), Sim::us(35), Sim::us(70),
	Sim::us(3000), Sim::us(200),
	Sim::us(5), Sim::us(300 + 90 + 30),
	Sim::us(140), Sim::us(260),
	Sim::us(150),
	/* A device: cells of 100 us +-30 %; lows of 35 % and 65 % of the
	 * cell, +-5 %; the stop bit 70 us +-30 %
	 */
	Sim::us(70), Sim::us(130), 30, 40, 60, 70, Sim::us(49), Sim::us(91),
};

AdbHostSpec::AdbHostSpec(AdbBus *bus, const char *name, const AdbHostTiming *timing)
	: AdbHost(bus, name), m_sim(bus->sim()), m_t(timing),
	  m_state(IDLE), m_timer(bus->sim(), this)
{
}

void AdbHostSpec::add(bool low, Sim::time_ps_t length)
{
	TDL_ASSERT(m_seg_count < MAX_SEGMENTS);
	m_seg[m_seg_count++] = { low, length };
}

/* Bits, most significant first: a low part, then the rest of the cell */
void AdbHostSpec::add_bits(const uint8_t *data, unsigned int bits)
{
	for (unsigned int i = 0; i < bits; i++) {
		bool one = (data[i / 8] >> (7 - i % 8)) & 1;
		Sim::time_ps_t low = one ? m_t->low_1 : m_t->low_0;
		add(true, low);
		add(false, m_t->cell - low);
	}
}

void AdbHostSpec::play(Next next)
{
	m_next = next;
	m_seg_next = 0;
	m_state = SENDING;
	pull(m_seg[0].low);
	m_timer.start_in(m_seg[0].length);
}

void AdbHostSpec::command(uint8_t cmd, const uint8_t *data, unsigned int len)
{
	TDL_ASSERT(m_state == IDLE);
	if (is_listen(cmd)) {
		TDL_ASSERT(len >= 2 && len <= 8);
		memcpy(m_listen, data, len);
		m_listen_len = len;
	}
	memset(&m_result, 0, sizeof(m_result));
	m_cmd = cmd;
	m_bus_reset = false;
	m_falls = m_rises = 0;

	m_seg_count = 0;
	add(true, m_t->attention);
	add(false, m_t->sync);
	add_bits(&cmd, 8);
	add(true, m_t->stop);
	play(NEXT_AFTER_STOP);
}

void AdbHostSpec::reset()
{
	TDL_ASSERT(m_state == IDLE);
	memset(&m_result, 0, sizeof(m_result));
	m_cmd = 0;
	m_bus_reset = true;
	m_seg_count = 0;
	add(true, m_t->reset);
	play(NEXT_DONE);
}

void AdbHostSpec::expired(Sim::Timer *timer)
{
	switch (m_state) {
	case SENDING:
		if (++m_seg_next < m_seg_count) {
			pull(m_seg[m_seg_next].low);
			m_timer.start_in(m_seg[m_seg_next].length);
			return;
		}
		/* Released: the segments always end low */
		pull(false);
		if (m_next == NEXT_DONE) {
			finish(Result::OK);
			return;
		}
		m_release = m_sim->now();
		m_rise = bus()->level() ? m_release : 0;
		m_state = AFTER_STOP;
		m_timer.start(m_release + m_t->srq_sample, Sim::Timer::READ);
		return;

	case AFTER_STOP:
		if (!bus()->level()) {
			m_result.srq = true;
			m_state = SRQ;
			m_timer.start(m_release + m_t->srq_max);
			return;
		}
		after_rise();
		return;

	case SRQ:
		error("SRQ too long");
		finish(Result::ERROR);
		return;

	case WAIT_START:
		if ((m_cmd & 0x0c) == 0x0c) {
			finish(Result::NO_REPLY);
			return;
		}
		/* Flush, SendReset: the bus is ours again */
		finish(Result::OK);
		return;

	case LISTEN_TLT:
		m_seg_count = 0;
		{
			uint8_t start = 0x80;
			add_bits(&start, 1);
		}
		add_bits(m_listen, 8 * m_listen_len);
		add(true, m_t->stop);
		play(NEXT_DONE);
		return;

	case RECEIVING:
		/* The line stayed high: the reply is over */
		decode();
		return;

	case IDLE:
		return;
	}
}

/* The line rose after the command's stop bit (and the SRQ) */
void AdbHostSpec::after_rise()
{
	if ((m_cmd & 0x0c) == 0x08) {
		m_state = LISTEN_TLT;
		m_timer.start(m_rise + m_t->listen_tlt);
		return;
	}
	/* Talk: the reply's window. Flush, SendReset: the same wait */
	m_state = WAIT_START;
	m_timer.start(m_rise + m_t->tlt_max);
}

void AdbHostSpec::edge(Sim::time_ps_t t, bool level)
{
	switch (m_state) {
	case AFTER_STOP:
		if (level)
			m_rise = t;
		return;

	case SRQ:
		if (level) {
			m_rise = t;
			after_rise();
		}
		return;

	case WAIT_START:
		if (level || (m_cmd & 0x0c) != 0x0c) {
			if (!level)
				error("line low after a Flush or SendReset");
			return;
		}
		if (t < m_rise + m_t->tlt_min)
			error("reply starts before Tlt");
		m_state = RECEIVING;
		m_fall[m_falls++] = t;
		m_timer.cancel();
		return;

	case RECEIVING:
		if (level) {
			if (m_rises < MAX_EDGES)
				m_rise_at[m_rises++] = t;
			m_timer.start(t + m_t->frame_end);
		} else {
			if (m_falls == MAX_EDGES) {
				error("reply too long");
				return;
			}
			m_fall[m_falls++] = t;
			m_timer.cancel();
		}
		return;

	default:
		return;
	}
}

/* Cells from fall to fall, decided by comparing their low and high
 * parts. The last low is the stop bit.
 */
void AdbHostSpec::decode()
{
	const AdbHostTiming *t = m_t;

	if (m_rises != m_falls || m_falls < 2) {
		error("reply cut short");
		finish(Result::ERROR);
		return;
	}
	unsigned int cells = m_falls - 1;
	unsigned int bits = cells - 1;
	if (bits % 8 || bits < 16 || bits > 64) {
		error("reply is not 2 to 8 bytes");
		finish(Result::ERROR);
		return;
	}

	for (unsigned int i = 0; i < cells; i++) {
		Sim::time_ps_t low = m_rise_at[i] - m_fall[i];
		Sim::time_ps_t cell = m_fall[i + 1] - m_fall[i];
		bool one = low < cell - low;

		if (t->cell_max && (cell < t->cell_min || cell > t->cell_max))
			error("reply cell out of tolerance");
		unsigned int pct = (unsigned int)(low * 100 / cell);
		if (t->low_1_max_pct && one && (pct < t->low_1_min_pct || pct > t->low_1_max_pct))
			error("reply 1 out of tolerance");
		if (t->low_0_max_pct && !one && (pct < t->low_0_min_pct || pct > t->low_0_max_pct))
			error("reply 0 out of tolerance");
		if (i == 0) {
			if (!one)
				error("reply start bit is a 0");
			continue;
		}
		unsigned int b = i - 1;
		if (one)
			m_result.data[b / 8] |= 0x80 >> (b % 8);
	}
	Sim::time_ps_t stop = m_rise_at[cells] - m_fall[cells];
	if (t->stop_max && (stop < t->stop_min || stop > t->stop_max))
		error("reply stop bit out of tolerance");

	m_result.len = bits / 8;
	finish(m_result.error ? Result::ERROR : Result::OK);
}

/* The first error is kept */
void AdbHostSpec::error(const char *what)
{
	if (!m_result.error)
		m_result.error = what;
}

void AdbHostSpec::finish(Result::Status status)
{
	m_timer.cancel();
	m_state = IDLE;
	m_result.status = m_result.error ? Result::ERROR : status;
	done(m_bus_reset ? 0 : m_cmd, &m_result);
}
