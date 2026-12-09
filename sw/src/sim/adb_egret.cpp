/*
 * Egret, the controller (adb_egret.h)
 *
 * Cycles of Egret's 2.097152 MHz clock, counted from the instructions of
 * 341S0850 (egret-341s0850-adb-annotated.dis).
 */
#include <cstring>

#include "adb_egret.h"

#define PS_PER_S		1000000000000ull

/* A BRSET/BRCLR reads the port in its third cycle (an assumption) */
#define SAMPLE			2
/* A polling loop: BRSET/BRCLR 5, DECX/INCX 3, BNE/BPL/BMI 3 */
#define LOOP			11

/* SendCmd ($1C71): from its entry to the attention's BSET done ($1C86) */
#define CMD_ATTENTION		36
#define CMD_ATTENTION_V100	31	/* no +5V check at its entry */
#define ATTENTION		1677
#define SYNC			135
/* SendByte ($1BF6): the low and high parts of its bits. Bit 7: */
#define B7_LOW_0		136
#define B7_HIGH_0		74
#define B7_LOW_1		74
#define B7_HIGH_1		136
/* bits 6 to 1: */
#define B_LOW_0			137
#define B_HIGH_0		73
#define B_LOW_1			73
#define B_HIGH_1		137
/* bit 0, and the return after its release */
#define B0_LOW_0		135
#define B0_RET_0		6
#define B0_LOW_1		73
#define B0_RET_1		70
/* SendCmd: SendByte's return to the stop bit ($1CA2-$1CA7); the stop bit */
#define STOP_AFTER		69
#define STOP			146

/* After the stop bit's release: the SRQ sample ($1CB8), the wait for its
 * end ($1CBF, 74 turns), to $1CD1 with or without an SRQ
 */
#define SRQ_AT			6
#define SRQ_WAIT_AT		18
#define SRQ_WAIT_LOOPS		74
#define T1_NO_SRQ		11
#define T1_AFTER_SRQ		11
/* Talk: from $1CD1 to the window ($1CE4, 47 turns); the start bit's low
 * ($1CF1, 11) and high ($1CFE, 15); the bits' loops
 */
#define WINDOW_AT		23
#define WINDOW_LOOPS		47
#define START_LOW_AT		7
#define START_LOW_LOOPS		11
#define START_HIGH_AT		7
#define START_HIGH_LOOPS	15
#define BIT_LOW_AT		10	/* $1D07 to $1D0A */
#define BIT_HIGH_AT		10	/* $1D0A taken to $1D15 */
#define TAIL_LOOPS		16	/* $1D22 */
#define NEXT_AT			35	/* the bit's fall to $1D47 */
#define NEXT_LOW_AT		8	/* $1D47 taken to the bne at $1D0E, X = 2 */
#define NEXT_X			2
/* From the BRSET/BRCLR that decides to SendCmd's return: the frame over
 * at $1D47, no data bit ($1D04), the tail's end ($1D28), the 8th byte;
 * Talk R3's extra; the timeouts (window or start bit, SRQ too long, line
 * held low)
 */
#define RET_NEXT		53
#define RET_NO_DATA		62
#define RET_TAIL		64
#define RET_8TH			79
#define RET_R3			5
#define RET_TIMEOUT		27
#define RET_SRQ_LONG		34
#define RET_LOW			30
/* Listen: from $1CD1 to the start bit ($1D97); start bit; between bytes,
 * SendByte's return to the next byte's bit 7; to the stop bit; the stop
 * bit; to the return
 */
#define LISTEN_AT		412
#define LISTEN_START_LOW	73
#define LISTEN_START_HIGH	135
#define LISTEN_NEXT		66
#define LISTEN_STOP_AFTER	67
#define LISTEN_STOP		147
#define LISTEN_RETURN		8
/* SendReset ($13DE) */
#define RESET_AT		5
#define RESET_LOW		6312
#define RESET_AFTER		284

AdbHostEgret::AdbHostEgret(AdbBus *bus, const char *name, bool v100)
	: AdbHost(bus, name), m_sim(bus->sim()), m_timer(bus->sim(), this), m_state(IDLE),
	  m_v100(v100)
{
}

uint64_t AdbHostEgret::now_cycle() const
{
	unsigned __int128 n = (unsigned __int128)m_sim->now() * CLOCK_HZ;
	return (uint64_t)((n + PS_PER_S - 1) / PS_PER_S);
}

Sim::time_ps_t AdbHostEgret::time_of(uint64_t c) const
{
	return (Sim::time_ps_t)((unsigned __int128)c * PS_PER_S / CLOCK_HZ);
}

/* Something that drives, or is done, at cycle c */
void AdbHostEgret::at(uint64_t c, State s)
{
	m_state = s;
	m_c = c;
	m_timer.start(time_of(c), Sim::Timer::DRIVE);
}

/* The BRSET/BRCLR that starts at cycle c, reading the line */
void AdbHostEgret::sample_at(uint64_t c, State s)
{
	m_state = s;
	m_c = c;
	m_timer.start(time_of(c + SAMPLE), Sim::Timer::READ);
}

void AdbHostEgret::add_edge(uint64_t c, bool low)
{
	TDL_ASSERT(m_tx_count < MAX_EDGES);
	m_tx[m_tx_count++] = { c, low };
}

/* SendByte: v's bits from cycle c, where bit 7's low starts. The cycle
 * SendByte returns
 */
uint64_t AdbHostEgret::add_byte(uint64_t c, uint8_t v)
{
	for (int i = 7; i >= 0; i--) {
		bool one = (v >> i) & 1;
		unsigned int low, high;

		if (i == 7) {
			low = one ? B7_LOW_1 : B7_LOW_0;
			high = one ? B7_HIGH_1 : B7_HIGH_0;
		} else if (i > 0) {
			low = one ? B_LOW_1 : B_LOW_0;
			high = one ? B_HIGH_1 : B_HIGH_0;
		} else {
			low = one ? B0_LOW_1 : B0_LOW_0;
			high = one ? B0_RET_1 : B0_RET_0;
		}
		add_edge(c, true);
		add_edge(c + low, false);
		c += low + high;
	}
	return c;
}

void AdbHostEgret::play(After after)
{
	m_after = after;
	m_tx_next = 0;
	at(m_tx[0].c, TX);
}

void AdbHostEgret::reset()
{
	TDL_ASSERT(m_state == IDLE);
	memset(&m_result, 0, sizeof(m_result));
	m_cmd = 0;
	m_bus_reset = true;
	m_flags = 0;
	m_len = 0;

	uint64_t c = now_cycle() + RESET_AT;
	m_tx_count = 0;
	add_edge(c, true);
	add_edge(c + RESET_LOW, false);
	m_done_c = c + RESET_LOW + RESET_AFTER;
	play(AFTER_DONE);
}

void AdbHostEgret::command(uint8_t cmd, const uint8_t *data, unsigned int len)
{
	TDL_ASSERT(m_state == IDLE);
	memset(&m_result, 0, sizeof(m_result));
	m_cmd = cmd;
	m_bus_reset = false;
	m_flags = 0;
	m_len = 0;
	if (is_listen(cmd)) {
		TDL_ASSERT(len >= 2 && len <= 8);
		memcpy(m_listen, data, len);
		m_listen_len = len;
	}

	uint64_t c = now_cycle() + (m_v100 ? CMD_ATTENTION_V100 : CMD_ATTENTION);
	m_tx_count = 0;
	add_edge(c, true);
	c += ATTENTION;
	add_edge(c, false);
	c += SYNC;
	c = add_byte(c, cmd) + STOP_AFTER;
	add_edge(c, true);
	add_edge(c + STOP, false);
	play(AFTER_COMMAND);
}

/* $1CD1: the line is high after the stop bit (and the SRQ) */
void AdbHostEgret::after_rise(uint64_t t1)
{
	if (!is_listen(m_cmd)) {
		/* Talk, and Flush: the reply's window */
		m_count = 0;
		sample_at(t1 + WINDOW_AT, WINDOW);
		return;
	}

	uint64_t c = t1 + LISTEN_AT;
	m_tx_count = 0;
	add_edge(c, true);
	add_edge(c + LISTEN_START_LOW, false);
	c += LISTEN_START_LOW + LISTEN_START_HIGH;
	for (unsigned int i = 0; i < m_listen_len; i++) {
		c = add_byte(c, m_listen[i]);
		c += i + 1 < m_listen_len ? LISTEN_NEXT : LISTEN_STOP_AFTER;
	}
	add_edge(c, true);
	add_edge(c + LISTEN_STOP, false);
	m_done_c = c + LISTEN_STOP + LISTEN_RETURN;
	play(AFTER_DONE);
}

void AdbHostEgret::expired(Sim::Timer *timer)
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
			after_rise(m_release + T1_NO_SRQ);
			return;
		}
		m_flags |= F_SRQ;
		m_count = 0;
		sample_at(m_release + SRQ_WAIT_AT, SRQ_WAIT);
		return;

	case SRQ_WAIT:
		if (high) {
			after_rise(m_c + T1_AFTER_SRQ);
			return;
		}
		if (++m_count == SRQ_WAIT_LOOPS) {
			m_flags = (m_flags | F_SRQ_LONG | F_TIMEOUT) & ~F_SRQ;
			at(m_c + RET_SRQ_LONG, FINISHING);
			return;
		}
		sample_at(m_c + LOOP, SRQ_WAIT);
		return;

	case WINDOW:
		if (!high) {
			m_count = 0;
			sample_at(m_c + START_LOW_AT, START_LOW);
			return;
		}
		if (++m_count == WINDOW_LOOPS) {
			m_flags |= F_TIMEOUT;
			at(m_c + RET_TIMEOUT, FINISHING);
			return;
		}
		sample_at(m_c + LOOP, WINDOW);
		return;

	case START_LOW:
		if (high) {
			m_count = 0;
			sample_at(m_c + START_HIGH_AT, START_HIGH);
			return;
		}
		if (++m_count == START_LOW_LOOPS) {
			m_flags |= F_TIMEOUT;
			at(m_c + RET_TIMEOUT, FINISHING);
			return;
		}
		sample_at(m_c + LOOP, START_LOW);
		return;

	case START_HIGH:
		if (!high) {
			m_x = 0;
			m_acc = 0;
			m_bits = 0;
			sample_at(m_c + BIT_LOW_AT, BIT_LOW);
			return;
		}
		/* No data bit: 0 bytes, no error */
		if (++m_count == START_HIGH_LOOPS) {
			end_frame(RET_NO_DATA);
			return;
		}
		sample_at(m_c + LOOP, START_HIGH);
		return;

	case BIT_LOW:
		if (high) {
			sample_at(m_c + BIT_HIGH_AT, BIT_HIGH);
			return;
		}
		/* X is 8 bits: wrapped, the line is held low ($1D52) */
		if (++m_x == 0) {
			m_flags |= F_LOW;
			at(m_c + RET_LOW, FINISHING);
			return;
		}
		sample_at(m_c + LOOP, BIT_LOW);
		return;

	case BIT_HIGH:
		if (!high) {
			bit(m_x & 0x80);
			return;
		}
		/* BPL on 8 bits: a low of 128 samples or more is already
		 * "negative"
		 */
		if (--m_x & 0x80)
			sample_at(m_c + LOOP, BIT_HIGH2);
		else
			sample_at(m_c + LOOP, BIT_HIGH);
		return;

	case BIT_HIGH2:
		if (!high) {
			bit(m_x & 0x80);
			return;
		}
		m_count = 0;
		sample_at(m_c + LOOP, BIT_TAIL);
		return;

	case BIT_TAIL:
		if (!high) {
			bit(true);
			return;
		}
		/* The line stayed high: the end of the frame */
		if (++m_count == TAIL_LOOPS) {
			end_frame(RET_TAIL);
			return;
		}
		sample_at(m_c + LOOP, BIT_TAIL);
		return;

	case NEXT:
		if (!high) {
			m_x = NEXT_X;
			sample_at(m_c + NEXT_LOW_AT, BIT_LOW);
			return;
		}
		/* The low already over (< ~17 us): the end of the frame */
		end_frame(RET_NEXT);
		return;
	}
}

/* $1D2B: the bit is the sign of the counter, at the fall sampled at m_c */
void AdbHostEgret::bit(bool one)
{
	m_acc = (uint8_t)((m_acc << 1) | one);
	if (++m_bits == 8) {
		m_data[m_len++] = m_acc;
		m_acc = 0;
		m_bits = 0;
		/* The 8th byte: back at once, the device's stop bit still on */
		if (m_len == 8) {
			end_frame(RET_8TH);
			return;
		}
	}
	sample_at(m_c + NEXT_AT, NEXT);
}

void AdbHostEgret::end_frame(unsigned int ret)
{
	if ((m_cmd & 0x0f) == 0x0f)
		ret += RET_R3;
	at(m_c + ret, FINISHING);
}

void AdbHostEgret::finish()
{
	m_timer.cancel();
	m_state = IDLE;

	m_result.srq = m_flags & F_SRQ;
	/* Held low: the byte count isn't set, 0 */
	if (m_flags & F_LOW)
		m_len = 0;
	m_result.len = m_len;
	memcpy(m_result.data, m_data, m_len);
	/* $1D56: Talk R3's first byte loses bit 4 */
	if ((m_cmd & 0x0f) == 0x0f && m_len)
		m_result.data[0] &= ~0x10;
	if (m_flags & F_LOW) {
		m_result.status = Result::ERROR;
		m_result.error = "Egret: line held low";
	} else if (m_flags & F_SRQ_LONG) {
		m_result.status = Result::ERROR;
		m_result.error = "Egret: SRQ too long";
	} else if (m_flags & F_TIMEOUT) {
		m_result.status = Result::NO_REPLY;
	} else {
		m_result.status = Result::OK;
	}
	done(m_bus_reset ? 0 : m_cmd, &m_result);
}

/*
 * The controller: the main loop ($1034-$1137) and the host commands
 * ($138D-$14A0)
 */

/* An outer pass of the countdown ($103A-$1066): 9 or 8 inner passes */
#define OUTER_TYPE0		1957
#define OUTER_TYPE1		1979
#define INNER_TYPE0		(OUTER_TYPE0 / 9)
#define INNER_TYPE1		(OUTER_TYPE1 / 8)
/* The countdown's end to the autopoll's SendCmd entry ($1068-$107A),
 * so that the attention comes 34 us after the passes
 */
#define POLL_CALL		35
/* The search ($108F-$1137), from the review of the code: to the first
 * Talk's SendCmd entry ($1092-$109C); before the gap: after a poll with an
 * SRQ but no data, after one with data, after a failed search Talk, after
 * the $B3 one failed; per address looked at: $B3 skipped ($B4 in the
 * unlisted loop), $B4 reached in the listed loop, the device-list test
 * $1121 (L(a), below) and its surroundings; from the loop to SendCmd
 * ($10E4 for $B3)
 */
#define SEARCH_CALL		22
#define PRE_NO_DATA		15
#define PRE_DATA		5
#define PRE_FAILED		5
#define PRE_B3_FAILED		12
#define VISIT_SKIP		15
#define VISIT_B4		21
#define VISIT_LISTED		(15 + 6 + 3)
#define VISIT_UNLISTED		(15 + 3)
#define ENTRY			11
#define ENTRY_B3		15
/* After a poll with no reply and no SRQ, to the countdown's restart */
#define SILENT_RESTART		10
/* GAP ($1DD7): $A5 * 210 + 15 cycles */
#define GAP_TURN		210
#define GAP_EXTRA		15

/* $1B65: the keys sniffed in Talk 2/R0 replies, and their bits in $A1 */
#define SNIFF_CONTROL		0x36
#define SNIFF_COMMAND		0x37
#define SNIFF_POWER		0x7f
#define KEYS_CONTROL		0x01
#define KEYS_COMMAND		0x04
#define KEYS_POWER		0x20
#define KEYS_RESET		(KEYS_CONTROL | KEYS_COMMAND | KEYS_POWER)
#define KEYS_NMI		(KEYS_COMMAND | KEYS_POWER)

EgretController::EgretController(AdbBus *bus, const char *name, const Config *config)
	: m_host(bus, name, config && config->v100), m_timer(bus->sim(), this), m_step(WAIT),
	  m_autopoll(false), m_devices(0x000c), m_b3(3), m_b4(2), m_cd(0), m_ce(0),
	  m_keys(0), m_rx(), m_talk_pending(false), m_mac_pending(false), m_mac_reset(false)
{
	static const Config defaults = { false, false, 11, 15, true };
	m_config = config ? *config : defaults;
	memset(&m_estats, 0, sizeof(m_estats));
	m_host.set_client(this);
	restart(m_host.now_cycle());
}

uint64_t EgretController::gap() const
{
	/* DECA from 0 wraps: 256 turns */
	unsigned int n = m_config.gap ? m_config.gap : 256;
	return (uint64_t)n * GAP_TURN + GAP_EXTRA;
}

/* $1034: the countdown starts over */
void EgretController::restart(uint64_t c)
{
	uint8_t n = (uint8_t)(m_config.rate - 2);
	unsigned int passes = n ? n : 256;

	m_step = WAIT;
	m_base_c = c;
	m_poll_c = c + (uint64_t)passes * (m_config.type1 ? OUTER_TYPE1 : OUTER_TYPE0) +
		   POLL_CALL;
	schedule();
}

/* In the countdown: the autopoll, or Mac OS's command between passes */
void EgretController::schedule()
{
	if (m_step != WAIT)
		return;
	uint64_t next = m_poll_c;
	if (m_mac_pending) {
		uint64_t inner = m_config.type1 ? INNER_TYPE1 : INNER_TYPE0;
		uint64_t now = m_host.now_cycle();
		uint64_t passes = now > m_base_c ? (now - m_base_c + inner - 1) / inner : 1;
		uint64_t b = m_base_c + (passes ? passes : 1) * inner;
		if (b < next)
			next = b;
	}
	m_timer.start(m_host.time_of(next));
}

void EgretController::talk_at(uint64_t c, Step step, unsigned int addr)
{
	m_step = step;
	m_cd = addr;
	m_talk_pending = true;
	m_timer.start(m_host.time_of(c));
}

void EgretController::expired(Sim::Timer *timer)
{
	uint64_t now = m_host.now_cycle();

	if (m_talk_pending) {
		m_talk_pending = false;
		m_stats.polls++;
		m_host.talk(m_cd, 0);
		return;
	}
	if (m_step != WAIT)
		return;

	if (m_mac_pending && now < m_poll_c) {
		m_mac_pending = false;
		m_step = MAC;
		m_mac_c = now;
		if (m_mac_reset) {
			/* $13D1: autopoll current 3, previous 2 */
			m_b3 = 3;
			m_b4 = 2;
			m_host.reset();
			return;
		}
		/* $1397: commands 2 to 7 are refused, nothing on the bus */
		unsigned int low = m_mac_cmd & 0x0f;
		if (low >= 2 && low <= 7) {
			AdbHost::Result r = {};
			r.status = AdbHost::Result::ERROR;
			r.error = "Egret: reserved command";
			m_step = WAIT;
			schedule();
			if (m_client)
				m_client->command_done(m_mac_cmd, &r);
			return;
		}
		if (low)
			target(m_mac_cmd >> 4);
		m_host.command(m_mac_cmd, m_mac_data, m_mac_len);
		return;
	}

	if (!m_autopoll) {
		restart(now);
		return;
	}
	m_step = POLL;
	m_stats.polls++;
	m_host.talk(m_b3, 0);
}

/* $148B: a host command to a listed address makes it current */
void EgretController::target(unsigned int addr)
{
	if (!m_config.v100 && !listed(addr))
		return;
	if (addr == m_b3)
		return;
	m_b4 = m_b3;
	m_b3 = addr;
}

/* $10AC: the responder becomes current, the old current previous */
void EgretController::make_current()
{
	if (m_b3 == m_ce)
		return;
	m_b4 = m_b3;
	m_b3 = m_ce;
}

/* $1121, with its JSR: longer for addresses 8-15 ($C9) */
static unsigned int list_test(unsigned int a)
{
	return (a < 8 ? 34 : 39) + 9 * ((a & 7) + 1);
}

/* $10BB: a gap, then the next listed address going down. Back at $B4:
 * $B3 once more ($10E4)
 */
void EgretController::search_listed(uint64_t c, bool with_gap)
{
	if (with_gap)
		c += gap();
	for (;;) {
		m_cd = (m_cd - 1) & 15;
		if (m_cd == m_b3) {
			c += VISIT_SKIP;
			continue;
		}
		if (m_cd == m_b4) {
			c += VISIT_B4;
			talk_at(c + ENTRY_B3, S_B3, m_b3);
			return;
		}
		c += VISIT_LISTED + list_test(m_cd);
		if (listed(m_cd)) {
			talk_at(c + ENTRY, S_LISTED, m_cd);
			return;
		}
	}
}

/* $10FD: a gap, then the next unlisted address going down. Back at $B4:
 * the search is over ($10AC)
 */
void EgretController::search_unlisted(uint64_t c, bool with_gap)
{
	if (with_gap)
		c += gap();
	for (;;) {
		m_cd = (m_cd - 1) & 15;
		if (m_cd == m_b4) {
			c += VISIT_SKIP;
			make_current();
			restart(c);
			return;
		}
		c += VISIT_UNLISTED + list_test(m_cd);
		if (!listed(m_cd)) {
			talk_at(c + ENTRY, S_UNLISTED, m_cd);
			return;
		}
	}
}

/*
 * $1B68: Talk 2/R0 replies are scanned for Control, Command and Power, in
 * the receive buffer ($99, $9A: stale where the reply was shorter). Any
 * other key forgets them. Command+Power is an NMI, and the reply is
 * dropped, when Mac OS enabled it ($A2.2); Control+Command+Power restarts
 * the Mac. True if dropped.
 */
bool EgretController::sniff()
{
	bool dropped = false;

	for (unsigned int i = 0; i < 2; i++) {
		uint8_t b = m_rx[i];
		uint8_t k = b & 0x7f;
		bool down = !(b & 0x80);

		if (k == SNIFF_CONTROL) {
			m_keys = down ? (m_keys | KEYS_CONTROL) : (m_keys & ~KEYS_CONTROL);
		} else if (k == SNIFF_COMMAND) {
			m_keys = down ? (m_keys | KEYS_COMMAND) : (m_keys & ~KEYS_COMMAND);
		} else if (k == SNIFF_POWER) {
			if ((m_rx[0] & 0x7f) == 0x7f && (m_rx[1] & 0x7f) == 0x7f)
				m_keys = down ? (m_keys | KEYS_POWER) : (m_keys & ~KEYS_POWER);
		} else {
			m_keys = 0;
		}
		if ((m_keys & 0x3f) == KEYS_RESET) {
			m_keys = 0;
			m_estats.resets++;
		} else if ((m_keys & 0x3f) == KEYS_NMI && m_config.nmi) {
			m_keys = 0;
			m_estats.nmis++;
			dropped = true;
		}
	}
	return dropped;
}

void EgretController::done(AdbHost *host, uint8_t cmd, const AdbHost::Result *r)
{
	uint64_t now = m_host.now_cycle();
	AdbHost::Result res = *r;
	uint8_t f = m_host.flags();

	/* The receive buffer keeps what the last replies left */
	for (unsigned int i = 0; i < r->len && i < 2; i++)
		m_rx[i] = r->data[i];
	if (cmd == 0x2c && !(f & (AdbHostEgret::F_TIMEOUT | AdbHostEgret::F_LOW)) && sniff()) {
		/* Dropped: a timeout with no data */
		res.status = AdbHost::Result::NO_REPLY;
		res.len = 0;
		f |= AdbHostEgret::F_TIMEOUT;
	}
	if (res.status == AdbHost::Result::ERROR) {
		m_stats.errors++;
		m_stats.last_error = res.error;
	}
	/* A reply, even of 0 bytes, or with the line held low */
	bool data = !(f & AdbHostEgret::F_TIMEOUT);
	bool srq = f & AdbHostEgret::F_SRQ;
	if (srq && m_step != MAC)
		m_stats.srqs++;

	switch (m_step) {
	case WAIT:
		return;

	case MAC: {
		bool talk = !m_mac_reset && AdbHost::is_talk(cmd);
		/* Listen, Flush, SendReset: a plain ack, the flags thrown away */
		if (!talk) {
			memset(&res, 0, sizeof(res));
			res.status = AdbHost::Result::OK;
		}
		if (talk || m_config.v100) {
			restart(now);
		} else {
			/* The countdown goes on: this pass took longer */
			m_step = WAIT;
			m_poll_c += now - m_mac_c;
			m_base_c = now;
			schedule();
		}
		/* Free again: Mac OS may send its next command from here */
		if (m_client)
			m_client->command_done(m_mac_reset ? 0 : cmd, &res);
		return;
	}

	case POLL:
		if (!data && !srq) {
			restart(now + SILENT_RESTART);
			return;
		}
		if (data) {
			if (m_client && res.len)
				m_client->report(m_b3, res.data, res.len);
			if (!srq) {
				restart(now);
				return;
			}
		}
		/* The search: $B4 first */
		m_ce = m_b3;
		talk_at(now + (data ? PRE_DATA : PRE_NO_DATA) + gap() + SEARCH_CALL, S_B4, m_b4);
		return;

	case S_B4:
		if (!data) {
			search_listed(now + PRE_FAILED, true);
			return;
		}
		m_ce = m_cd;
		if (m_client && res.len)
			m_client->report(m_cd, res.data, res.len);
		if (srq) {
			search_listed(now + PRE_FAILED, true);
			return;
		}
		make_current();
		restart(now);
		return;

	case S_LISTED:
		if (!data) {
			search_listed(now + PRE_FAILED, true);
			return;
		}
		/* The SRQ is not checked again */
		m_ce = m_cd;
		if (m_client && res.len)
			m_client->report(m_cd, res.data, res.len);
		make_current();
		restart(now);
		return;

	case S_B3:
		if (data) {
			m_ce = m_cd;
			if (m_client && res.len)
				m_client->report(m_cd, res.data, res.len);
			make_current();
			restart(now);
			return;
		}
		m_cd = m_b4;
		search_unlisted(now + PRE_B3_FAILED, true);
		return;

	case S_UNLISTED:
		if (data) {
			/* Reported, not made current */
			if (m_client && res.len)
				m_client->report(m_cd, res.data, res.len);
			if (!srq) {
				make_current();
				restart(now);
				return;
			}
		}
		search_unlisted(now + PRE_FAILED, true);
		return;
	}
}

void EgretController::reset()
{
	TDL_ASSERT(!busy());
	m_mac_reset = true;
	m_mac_pending = true;
	schedule();
}

void EgretController::command(uint8_t cmd, const uint8_t *data, unsigned int len)
{
	TDL_ASSERT(!busy() && len <= 8);
	m_mac_reset = false;
	m_mac_cmd = cmd;
	memcpy(m_mac_data, data, len);
	m_mac_len = len;
	m_mac_pending = true;
	schedule();
}

/* Pseudo-command $01: on makes 3 current and 2 previous. On 344S0100,
 * pseudo-commands restart the countdown too
 */
void EgretController::set_autopoll(bool on)
{
	m_autopoll = on;
	if (on) {
		m_b3 = 3;
		m_b4 = 2;
	}
	if (m_config.v100 && m_step == WAIT)
		restart(m_host.now_cycle());
}

/* Pseudo-command $19 */
void EgretController::set_devices(const uint8_t *table, unsigned int count)
{
	uint16_t mask = 0;

	for (unsigned int i = 0; i < count; i++)
		mask |= 1u << (table[i] & 15);
	m_devices = mask;
	if (m_config.v100 && m_step == WAIT)
		restart(m_host.now_cycle());
}
