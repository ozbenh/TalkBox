/*
 * Behavioural model of the A9M3501 and A9M0115 ADB keyboards (kbd_a9m.h)
 *
 * Times are in machine cycles of the keyboard's own clock (2.5 us at
 * 6 MHz), counted from the 3501's instructions (a9m3501-bus-annotated.dis,
 * addresses in comments). "Measured" marks those taken from the
 * cycle-level 8049 simulation of the ROMs, for code not analysed. The
 * 0115 runs the same bus code; where its timing differs, it says so.
 */
#include <cmath>
#include <cstring>

#include "kbd_a9m.h"

#define CYC_PS			2500000.0	/* 15 clocks at 6 MHz */

/* Power-on, or the 0115's restart, to the first poll (measured) */
#define POWER_ON_3501		611
#define POWER_ON_0115		674
/* The 3501's reset ($01E) to the first poll (measured) */
#define RESET_3501		469
/* Flush ($459; 0115 $455) to the first poll (measured) */
#define FLUSH_3501		462
#define FLUSH_0115		533

/* Main loop, from the poll ($050 JT1): when T is cleared and the extra
 * length of the pass, by path; the attention's handler ($413)
 */
#define T_CLEAR_HIGH		5	/* $059 path */
#define T_CLEAR_FIRST_LOW	6	/* $05A */
#define T_CLEAR_EDGE		8	/* $054 -> $05B */
#define PASS_FIRST_LOW		1
#define PASS_EDGE		3
#define ATT_ENTRY		9	/* $057 jmp $413 */

/* Passes from poll to poll, line high (3501, 0115: measured) */
#define PASS_IDLE_3501		17	/* unaddressed: 42.5 us */
#define PASS_MOD_3501		109	/* 272.5 us */
#define PASS_ROW_3501		115	/* 287.5 us */
#define PASS_FIFO_3501		41	/* 102.5 us */
#define PASS_MOD_0115		105
#define PASS_ROW_0115		111
#define PASS_FIFO_0115		37
#define SCAN_PASSES		18	/* modifiers, rows 15 to 0, FIFO */
#define FIFO_PASS		(SCAN_PASSES - 1)

/* Extra length of passes with key events, from a review of the ROM
 * (measured, fitted), averaged where it depends on where keys sit in
 * the list of held keys. Row pass: downs, ups, both; each down; each up
 * (and per other held key). FIFO pass: once; each down reported (and
 * per other held key; the 0115 4 less). Modifier pass: once, each down,
 * each up (the 0115 2 less a key).
 */
#define ROW_DOWNS		53
#define ROW_UPS			56
#define ROW_BOTH		101
#define ROW_DOWN		35
#define ROW_UP			117
#define ROW_UP_HELD		16
#define FIFO_EXTRA		51
#define FIFO_DOWN		252
#define FIFO_DOWN_HELD		12
#define FIFO_0115		4
#define MOD_DOWN		74
#define MOD_UP			100
#define MOD_0115		2

/* Attention ($413): two loops of checks 4 cycles apart; the reset */
#define ATT_A_FIRST		3	/* $416 */
#define ATT_A_CHECKS		82
#define ATT_B_FIRST		333	/* $41C */
#define ATT_B_CHECKS		136
#define ATT_CHECK		4
#define ATT_RESET		880	/* $421 jmp $01E: the reset starts */

/* Receiver, from the check that saw the line rise ($416/$41C) or fall */
#define RX_SYNC			16	/* $430 call $623: high check 0 */
#define RX_SYNC_SRQ		17	/* $42B cpl f0 on the way */
#define RX_LOW_FIRST		6	/* $66C, $66D djnz -> $601: low check 0 */
#define RX_LOW_FIRST_BYTE2	11	/* $66F..$676: low check 2 */
#define RX_LOW_FIRST_LISTEN	9	/* $50A/$529 call $600: low check 0 */
#define RX_SAMPLE		2
#define RX_LOW_CHECKS		16
#define RX_ENTER_HIGH		2	/* a JT1 that jumps */
#define RX_HIGH_LAST		34
#define RX_ONE_FROM		19	/* $649 cpl c comes before check 19 */
#define RX_RETURN		10	/* last fall to the caller ($672 ret) */
/* To the poll after giving up: from the last low check ($621, $692,
 * $5DC), from the last low check of $673 ($692), from high check 34
 * ($66A)
 */
#define RX_LOW_TIMEOUT		13
#define RX_LOW_TIMEOUT_BYTE2	11
#define RX_HIGH_TIMEOUT		13

/* After a command, from the sampled fall of its stop bit */
#define CMD_DECIDED		15	/* $445 or $437 */
#define CMD_IGNORED		22	/* $439 jmp $04D: the poll */
#define SRQ_START		19	/* $43B orl p1 done */
#define SRQ_END			79	/* $441 anl p1 done */
#define SRQ_POLL		84
#define STOP_FIRST_3501		21	/* $44B */
#define STOP_FIRST_0115		17	/* no "addressed" flag */
#define STOP_CHECK		4
#define STOP_CHECKS		35
#define STOP_GIVE_UP		9	/* last check to the poll ($44F) */

/* After the stop bit's rise was sampled ($44B) */
#define T_CLEAR_RISE		3	/* $452 mov t,a */
#define DISPATCH		9	/* $456 jmpp: the handler */
#define DISPATCH_IGNORED	14	/* $439 jmp $04D: the poll */
#define DISPATCH_R0_EMPTY	18	/* $45F..$49E */
#define SENDRESET		12	/* $421 jmp $01E: the reset starts */

/* Listen: the start bit's checks, from the rise sample; giving up */
#define LISTEN_R2_FIRST_3501	15	/* $504 */
#define LISTEN_R2_FIRST_0115	13
#define LISTEN_R3_FIRST		16	/* $522 */
#define LISTEN_CHECK		4
#define LISTEN_CHECKS		26
#define LISTEN_GIVE_UP		9
/* From the last fall of the data to the poll, by what was received */
#define LISTEN_R2_DONE		28	/* $510-$51B */
#define LISTEN_R3_00		23	/* $533 */
#define LISTEN_R3_FF		20	/* $53D jmp $459: the Flush */
#define LISTEN_R3_FD_UP		31
#define LISTEN_R3_FD_DOWN	39
#define LISTEN_R3_FE_COLL	34	/* $555 jb2 */
#define LISTEN_R3_FE		44
#define LISTEN_R3_3		38	/* $559-$56A */
#define LISTEN_R3_2		43
#define LISTEN_R3_5		48
#define LISTEN_R3_OTHER		46
#define LISTEN_R3_OTHER_0115	41	/* other handlers, 5 included */

/* Talk: the start bit's fall from the rise sample; the stop bit's
 * release to the poll (R0: measured)
 */
#define TLT_R3_3501		63
#define TLT_R3_0115		61
#define TLT_R0_ONE		65
#define TLT_R0_TWO		78
#define TLT_R2			80
#define TX_END			11	/* $5C5-$5C9 ret, jmp $04D */
#define TX_END_R0_3501		40
#define TX_END_R0_0115		41

/* Transmit, from the device's own fall of each bit */
#define TX_CELL			40
#define TX_LOW_1		14
#define TX_LOW_0		26
#define TX_STOP			26
#define TX_PRESTART_AT		5	/* $574: before the start bit's fall */
#define TX_PRESTART_POLL	5	/* after the fall it didn't make */
#define TX_T_CLEAR		1	/* $57A */
#define TX_CHECK_A		15
#define TX_CHECK_B		28
#define TX_CHECK_T		35
#define TX_ABORT_POLL		9	/* a failed check to the poll ($5DC) */

/* The 0115's main loop starts at $04B, one cycle further from its poll
 * ($04F): every jump back to it reaches the poll a cycle later
 */
#define MAIN_0115		1

/* Key codes the model needs */
#define KEY_DELETE		0x33
#define KEY_CONTROL		0x36
#define KEY_COMMAND		0x37
#define KEY_SHIFT		0x38
#define KEY_CAPS		0x39
#define KEY_OPTION		0x3a
#define KEY_CLEAR		0x47
#define KEY_SCROLL		0x6b
#define KEY_RSHIFT		0x7b
#define KEY_ROPTION		0x7c
#define KEY_RCONTROL		0x7d
#define KEY_POWER		0x7f

static bool is_modifier(unsigned int code)
{
	switch (code) {
	case KEY_CONTROL: case KEY_COMMAND: case KEY_SHIFT: case KEY_CAPS:
	case KEY_OPTION: case KEY_RSHIFT: case KEY_ROPTION: case KEY_RCONTROL:
	case KEY_POWER:
		return true;
	}
	return false;
}

/* The scan pass that sees a key: 0 for the modifiers, 1-16 for rows 15-0 */
static unsigned int key_pass(unsigned int code)
{
	return is_modifier(code) ? 0 : 16 - (code & 15);
}

KbdA9M::KbdA9M(AdbBus *bus, const char *name, const Config *config)
	: AdbBus::Port(bus, name), m_sim(bus->sim()), m_config(*config),
	  m_timer(bus->sim(), this), m_state(ST_OFF)
{
	m_cyc_ps = (uint64_t)llround(CYC_PS * (1.0 + config->ppm * 1e-6));
	memset(m_down, 0, sizeof(m_down));
	memset(&m_stats, 0, sizeof(m_stats));
	m_last_fall = 0;
	m_t_clear = 0;
	m_collision = false;
	m_seed = 0;
	m_leds = 7;
	reset(true);
	/* Not running until power-on */
	m_timer.cancel();
	m_state = ST_OFF;
	m_timer.start(config->power_on);
}

/* What samples the line runs after what changes it, at the same instant */
void KbdA9M::at(Sim::time_ps_t t, State s)
{
	bool read;

	switch (s) {
	case ST_POLL: case ST_ATT: case ST_RX_LOW: case ST_RX_HIGH:
	case ST_STOP_RISE: case ST_LISTEN:
		read = true;
		break;
	case ST_TX:
		read = m_tx[m_tx_next].action != TX_PULL &&
		       m_tx[m_tx_next].action != TX_RELEASE;
		break;
	default:
		read = false;
		break;
	}
	m_state = s;
	m_timer.start(t, read ? Sim::Timer::READ : Sim::Timer::DRIVE);
}

/* t: when the 3501 would poll, after a jump back to its main loop */
void KbdA9M::poll_at(Sim::time_ps_t t)
{
	if (m_config.model == A9M0115)
		t += cyc(MAIN_0115);
	at(t, ST_POLL);
}

void KbdA9M::edge(Sim::time_ps_t t, bool level)
{
	if (!level)
		m_last_fall = t;
}

void KbdA9M::key(unsigned int code, bool down)
{
	TDL_ASSERT(code < 128);
	m_down[code] = down;
}

void KbdA9M::reinit_keys()
{
	memset(m_image, 0, sizeof(m_image));
	m_fifo_head = m_fifo_count = m_fifo_used = 0;
	m_downs = 0;
	memset(m_downs_pending, 0, sizeof(m_downs_pending));
	m_pending = false;
	m_queue_pending = 0;
	m_scan = 0;
	m_f1 = true;
}

/* full: power-on, and the 0115's resets (a restart from $000). Else the
 * 3501's ($01E): address, SRQ enable, handler and keys only; the
 * collision flag and the random seed stay.
 */
void KbdA9M::reset(bool full)
{
	m_addr = 2;
	m_srq_enable = true;
	m_handler = m_config.model == A9M3501 && m_config.int_low ? 5 : 2;
	m_addressed = false;
	m_f0 = false;
	reinit_keys();
	if (full) {
		m_collision = false;
		m_seed = 0;
		m_leds = 7;
	}
	m_tx_count = m_tx_next = 0;
	pull(false);
}

void KbdA9M::power_on()
{
	reset(true);
	at(now() + cyc(m_config.model == A9M3501 ? POWER_ON_3501 : POWER_ON_0115), ST_POLL);
}

void KbdA9M::expired(Sim::Timer *timer)
{
	switch (m_state) {
	case ST_OFF:		power_on(); break;
	case ST_POLL:		poll(); break;
	case ST_ATT:		attention_check(); break;
	case ST_RESET:
		m_stats.resets++;
		if (m_config.model == A9M3501) {
			reset(false);
			poll_at(now() + cyc(RESET_3501));
		} else {
			power_on();
		}
		break;
	case ST_RX_LOW:		rx_low(); break;
	case ST_RX_HIGH:	rx_high(); break;
	case ST_STOP_RISE:	stop_rise(); break;
	case ST_SRQ_START:
		pull(true);
		m_stats.srqs++;
		at(m_stop_fall + cyc(SRQ_END), ST_SRQ_END);
		break;
	case ST_SRQ_END:
		pull(false);
		poll_at(m_stop_fall + cyc(SRQ_POLL));
		break;
	case ST_DISPATCH:	dispatch(); break;
	case ST_LISTEN:		listen_wait(); break;
	case ST_TX:		tx_event(); break;
	}
}

/*
 * The main loop ($04D-$063): one poll of the line per pass. Two low polls
 * with no falling edge between them (the T counter, cleared after each
 * poll) make an attention.
 */
void KbdA9M::poll()
{
	Sim::time_ps_t p = now();

	/* The 0115's random seed counts every pass */
	if (m_config.model == A9M0115)
		m_seed++;

	/* Key events found by the pass that just ended */
	for (unsigned int i = 0; i < m_queue_pending; i++) {
		m_fifo[(m_fifo_head + m_fifo_count) % FIFO_SIZE] = m_queue[i];
		m_fifo_count++;
		m_fifo_used++;
	}
	m_queue_pending = 0;
	m_pending = m_fifo_count > 0;

	unsigned int extra;
	if (line()) {
		m_f1 = true;
		m_t_clear = p + cyc(T_CLEAR_HIGH);
		extra = 0;
	} else if (m_f1) {
		m_f1 = false;
		m_t_clear = p + cyc(T_CLEAR_FIRST_LOW);
		extra = PASS_FIRST_LOW;
	} else if (fell_since(m_t_clear)) {
		m_t_clear = p + cyc(T_CLEAR_EDGE);
		extra = PASS_EDGE;
	} else {
		m_stats.attentions++;
		m_att_entry = p + cyc(ATT_ENTRY);
		m_att_checks = 0;
		at(m_att_entry + cyc(ATT_A_FIRST), ST_ATT);
		return;
	}
	/* Poll to poll: no jump back to the loop's top in between */
	at(p + pass_length(false) + cyc(extra), ST_POLL);
}

/* The pass starting now, line high: its length, and the key changes it
 * finds
 */
Sim::time_ps_t KbdA9M::pass_length(bool first_low)
{
	bool k3501 = m_config.model == A9M3501;

	if (k3501 && !m_addressed) {
		/* $062: the random seed counts the idle passes */
		m_seed++;
		return cyc(PASS_IDLE_3501);
	}

	unsigned int pass = m_scan;
	m_scan = (m_scan + 1) % SCAN_PASSES;

	unsigned int held = 0;
	for (unsigned int code = 0; code < 128; code++)
		held += m_image[code];

	/* The FIFO takes at most 32 events between two drains */
	unsigned int room = FIFO_SIZE - m_fifo_used;
	unsigned int n = 0;

	if (pass == FIFO_PASS) {
		/* Downs seen by the row passes, reported if still down */
		unsigned int extra = 0;
		int last = -1;
		for (unsigned int code = 0; code < 128; code++) {
			if (!(m_downs_pending[code / 32] & (1u << (code % 32))))
				continue;
			m_downs_pending[code / 32] &= ~(1u << (code % 32));
			m_downs--;
			if (!m_down[code]) {
				/* Released already: never reported */
				m_image[code] = false;
				continue;
			}
			if (n < room) {
				m_queue[n++] = code;
			} else {
				m_stats.dropped++;
			}
			extra += FIFO_DOWN + FIFO_DOWN_HELD * (held ? held - 1 : 0);
			last = code & 15;
		}
		m_queue_pending = n;
		/* The scan resumes from the row after the last one reported */
		if (last > 0)
			m_scan = 17 - last;
		else if (last == 0)
			m_scan = FIFO_PASS;
		if (extra)
			extra += FIFO_EXTRA - (k3501 ? 0 : FIFO_0115);
		return cyc((k3501 ? PASS_FIFO_3501 : PASS_FIFO_0115) + extra);
	}

	unsigned int downs = 0, ups = 0, extra = 0;
	for (unsigned int code = 0; code < 128; code++) {
		if (key_pass(code) != pass || m_down[code] == m_image[code])
			continue;
		/* A full FIFO: the change waits for a later scan */
		if (n >= room)
			continue;
		m_image[code] = m_down[code];
		if (pass == 0) {
			/* Modifiers go straight to the FIFO */
			m_queue[n++] = code | (m_down[code] ? 0 : 0x80);
			extra += (m_down[code] ? MOD_DOWN : MOD_UP) - (k3501 ? 0 : MOD_0115);
			(m_down[code] ? downs : ups)++;
		} else if (m_down[code]) {
			/* Downs wait for the FIFO pass */
			m_downs_pending[code / 32] |= 1u << (code % 32);
			m_downs++;
			extra += ROW_DOWN;
			downs++;
		} else {
			m_queue[n++] = code | 0x80;
			extra += ROW_UP + ROW_UP_HELD * (held ? held - 1 : 0);
			ups++;
		}
	}
	m_queue_pending = n;
	if (downs && ups)
		extra += ROW_BOTH;
	else if (downs)
		extra += ROW_DOWNS;
	else if (ups)
		extra += ROW_UPS;
	if (pass == 0)
		return cyc((k3501 ? PASS_MOD_3501 : PASS_MOD_0115) + extra);
	return cyc((k3501 ? PASS_ROW_3501 : PASS_ROW_0115) + extra);
}

/* $413: the attention lasts until the line rises, or becomes a reset */
void KbdA9M::attention_check()
{
	if (line()) {
		/* An SRQ is decided now, before the command comes */
		m_f0 = m_srq_enable && m_pending;
		rx_start_sync(now() + cyc(m_f0 ? RX_SYNC_SRQ : RX_SYNC));
		return;
	}
	m_att_checks++;
	if (m_att_checks < ATT_A_CHECKS)
		at(m_att_entry + cyc(ATT_A_FIRST + ATT_CHECK * m_att_checks), ST_ATT);
	else if (m_att_checks < ATT_A_CHECKS + ATT_B_CHECKS)
		at(m_att_entry + cyc(ATT_B_FIRST + ATT_CHECK * (m_att_checks - ATT_A_CHECKS)),
		   ST_ATT);
	else
		at(m_att_entry + cyc(ATT_RESET), ST_RESET);
}

/*
 * The receiver ($600-$692). Each bit: after its fall is sampled, a low
 * chain of checks finds the rise (check k), and a high chain from check
 * 15 - k finds the next fall. The bit is a 1 if that fall is seen from
 * high check 19 on: the high must outlast the low by a few samples.
 */
void KbdA9M::rx_start_sync(Sim::time_ps_t first_check)
{
	/* The sync is the high part of a junk bit, then 8 command bits */
	m_rx_for = RX_COMMAND;
	m_rx_bits = 9;
	m_rx_count = 0;
	m_rx_value = 0;
	m_rx_e = m_rx_i = 0;
	m_rx_e_at = first_check;
	at(first_check, ST_RX_HIGH);
}

/* High check i: 2 cycles apart, plus the cpl c before check 19 */
Sim::time_ps_t KbdA9M::rx_high_at(unsigned int i) const
{
	unsigned int c = RX_SAMPLE * (i - m_rx_e);
	if (i >= RX_ONE_FROM && m_rx_e < RX_ONE_FROM)
		c++;
	return m_rx_e_at + cyc(c);
}

void KbdA9M::rx_low()
{
	if (line()) {
		m_rx_e = m_rx_i = 15 - m_rx_k;
		m_rx_e_at = now() + cyc(RX_ENTER_HIGH);
		at(m_rx_e_at, ST_RX_HIGH);
		return;
	}
	if (++m_rx_k == RX_LOW_CHECKS) {
		rx_abort(now() + cyc(m_rx_byte2 ? RX_LOW_TIMEOUT_BYTE2 : RX_LOW_TIMEOUT));
		return;
	}
	at(now() + cyc(RX_SAMPLE), ST_RX_LOW);
}

void KbdA9M::rx_high()
{
	if (!line()) {
		/* The next fall: this bit is done */
		rx_bit_fall();
		return;
	}
	if (m_rx_i == RX_HIGH_LAST) {
		rx_abort(now() + cyc(RX_HIGH_TIMEOUT));
		return;
	}
	m_rx_i++;
	at(rx_high_at(m_rx_i), ST_RX_HIGH);
}

void KbdA9M::rx_bit_fall()
{
	m_rx_value = (m_rx_value << 1) | (m_rx_i >= RX_ONE_FROM ? 1 : 0);
	m_rx_count++;
	m_rx_fall = now();
	if (--m_rx_bits == 0) {
		rx_done();
		return;
	}
	/* Listen data: the second byte's first bit goes through $673 */
	if (m_rx_for == RX_LISTEN && m_rx_count == 9) {
		m_rx_k = 2;
		m_rx_byte2 = true;
		at(now() + cyc(RX_LOW_FIRST_BYTE2), ST_RX_LOW);
	} else {
		m_rx_k = 0;
		m_rx_byte2 = false;
		at(now() + cyc(RX_LOW_FIRST), ST_RX_LOW);
	}
}

/* $5DC: back to the main loop, nothing changed */
void KbdA9M::rx_abort(Sim::time_ps_t poll)
{
	m_stats.aborts++;
	poll_at(poll);
}

void KbdA9M::rx_done()
{
	if (m_rx_for == RX_COMMAND) {
		m_stats.commands++;
		m_stop_fall = m_rx_fall;
		command(m_rx_value & 0xff);
	} else {
		listen_done();
	}
}

/* The command is in, at the stop bit's sampled fall */
void KbdA9M::command(uint8_t cmd)
{
	bool k3501 = m_config.model == A9M3501;

	m_cmd = cmd;
	if ((cmd >> 4) == m_addr) {
		/* $445: the 3501 starts scanning at its first command */
		if (k3501 && !m_addressed) {
			m_addressed = true;
			m_scan = 0;
		}
		m_checks = 0;
		m_check_at = m_stop_fall + cyc(k3501 ? STOP_FIRST_3501 : STOP_FIRST_0115);
		at(m_check_at, ST_STOP_RISE);
		return;
	}
	/* For another device: the time for an SRQ, whatever the command */
	if (m_f0)
		at(m_stop_fall + cyc(SRQ_START), ST_SRQ_START);
	else
		poll_at(m_stop_fall + cyc(CMD_IGNORED));
}

void KbdA9M::stop_rise()
{
	if (line()) {
		m_rise = now();
		m_t_clear = m_rise + cyc(T_CLEAR_RISE);
		at(m_rise + cyc(DISPATCH), ST_DISPATCH);
		return;
	}
	/* Still low after ~390 us: given up, silently */
	if (++m_checks < STOP_CHECKS)
		at(m_check_at + cyc(STOP_CHECK * m_checks), ST_STOP_RISE);
	else
		poll_at(now() + cyc(STOP_GIVE_UP));
}

void KbdA9M::dispatch()
{
	bool k3501 = m_config.model == A9M3501;
	uint8_t data[2];
	unsigned int first;

	switch (m_cmd & 0x0f) {
	case 0x0:	/* SendReset, at our own address only */
		at(m_rise + cyc(SENDRESET), ST_RESET);
		return;
	case 0x1:	/* Flush: held keys are reported again */
		reinit_keys();
		at(now() + cyc(k3501 ? FLUSH_3501 : FLUSH_0115), ST_POLL);
		return;
	case 0xa:	/* Listen R2 */
	case 0xb:	/* Listen R3 */
		if ((m_cmd & 0x0f) == 0xb)
			first = LISTEN_R3_FIRST;
		else
			first = k3501 ? LISTEN_R2_FIRST_3501 : LISTEN_R2_FIRST_0115;
		m_checks = 0;
		m_check_at = m_rise + cyc(first);
		at(m_check_at, ST_LISTEN);
		return;
	case 0xc:	/* Talk R0 */
		talk_r0();
		return;
	case 0xe: {	/* Talk R2: modifiers and LEDs, 1 = up */
		/* Read live, as the firmware reads the rows and P2 */
		bool *img = m_down;
		data[0] = 0x80 | (!img[KEY_DELETE] << 6) | (!img[KEY_CAPS] << 5) |
			  (!img[KEY_POWER] << 4) |
			  (!(img[KEY_CONTROL] || img[KEY_RCONTROL]) << 3) |
			  (!(img[KEY_SHIFT] || img[KEY_RSHIFT]) << 2) |
			  (!(img[KEY_OPTION] || img[KEY_ROPTION]) << 1) |
			  !img[KEY_COMMAND];
		data[1] = (!img[KEY_CLEAR] << 7) | (!img[KEY_SCROLL] << 6) | 0x38 |
			  (m_leds & 7);
		unsigned int tlt = TLT_R2 + 2 * (img[KEY_RCONTROL] + img[KEY_RSHIFT] +
						  img[KEY_ROPTION]) +
				   (img[KEY_DELETE] ? 0 : 4);
		transmit(data, 2, tlt, TX_END);
		return;
	}
	case 0xf:	/* Talk R3: a random address nibble */
		if (k3501)
			m_seed = (uint8_t)((m_seed << 1) | (m_seed >> 7));
		data[0] = (m_down[KEY_POWER] ? 0 : 0x40) | (m_srq_enable ? 0x20 : 0) |
			  (m_seed & 0x0f);
		data[1] = m_handler;
		transmit(data, 2, k3501 ? TLT_R3_3501 : TLT_R3_0115, TX_END);
		return;
	default:	/* Listen R0, R1, Talk R1, reserved: nothing */
		poll_at(m_rise + cyc(DISPATCH_IGNORED));
		return;
	}
}

void KbdA9M::talk_r0()
{
	/* Measured: the 0115's own cycle included, taken off again */
	unsigned int end = m_config.model == A9M3501 ? TX_END_R0_3501 :
			   TX_END_R0_0115 - MAIN_0115;
	uint8_t data[2];

	if (!m_pending) {
		poll_at(m_rise + cyc(DISPATCH_R0_EMPTY));
		return;
	}
	data[0] = m_fifo[m_fifo_head];
	if (m_fifo_count >= 2) {
		data[1] = m_fifo[(m_fifo_head + 1) % FIFO_SIZE];
		m_tx_keys = 2;
		transmit(data, 2, TLT_R0_TWO, end);
	} else {
		data[1] = 0xff;
		m_tx_keys = 1;
		transmit(data, 2, TLT_R0_ONE, end);
	}
}

/* Listen: wait for the start bit, then the receiver takes 16 bits */
void KbdA9M::listen_wait()
{
	if (!line()) {
		m_rx_for = RX_LISTEN;
		m_rx_bits = 17;
		m_rx_count = 0;
		m_rx_value = 0;
		m_rx_fall = now();
		m_rx_k = 0;
		m_rx_byte2 = false;
		at(now() + cyc(RX_LOW_FIRST_LISTEN), ST_RX_LOW);
		return;
	}
	if (++m_checks < LISTEN_CHECKS)
		at(m_check_at + cyc(LISTEN_CHECK * m_checks), ST_LISTEN);
	else
		poll_at(now() + cyc(LISTEN_GIVE_UP));
}

void KbdA9M::listen_done()
{
	bool k3501 = m_config.model == A9M3501;
	uint8_t b1 = (m_rx_value >> 8) & 0xff;
	uint8_t b2 = m_rx_value & 0xff;
	Sim::time_ps_t t = m_rx_fall;
	unsigned int poll;

	if ((m_cmd & 0x0f) == 0xa) {
		m_leds = b2 & 7;
		poll_at(t + cyc(LISTEN_R2_DONE));
		return;
	}

	switch (b2) {
	case 0x00:
		m_addr = b1 & 0x0f;
		m_srq_enable = b1 & 0x20;
		poll = LISTEN_R3_00;
		break;
	case 0xfd:	/* move only with Command held */
		if (m_down[KEY_COMMAND]) {
			m_addr = b1 & 0x0f;
			poll = LISTEN_R3_FD_DOWN;
		} else {
			poll = LISTEN_R3_FD_UP;
		}
		break;
	case 0xfe:	/* move only without a collision */
		if (!m_collision) {
			m_addr = b1 & 0x0f;
			poll = LISTEN_R3_FE;
		} else {
			poll = LISTEN_R3_FE_COLL;
		}
		break;
	case 0xff:	/* a Flush, not a self-test */
		reinit_keys();
		at(t + cyc(LISTEN_R3_FF + (k3501 ? FLUSH_3501 : FLUSH_0115)), ST_POLL);
		return;
	case 0x03:
		m_handler = b2;
		poll = LISTEN_R3_3;
		break;
	case 0x02:
		m_handler = b2;
		poll = LISTEN_R3_2;
		break;
	case 0x05:
		if (k3501) {
			m_handler = b2;
			poll = LISTEN_R3_5;
		} else {
			poll = LISTEN_R3_OTHER_0115;
		}
		break;
	default:
		poll = k3501 ? LISTEN_R3_OTHER : LISTEN_R3_OTHER_0115;
		break;
	}
	poll_at(t + cyc(poll));
}

/*
 * The transmitter ($56C): the start bit's fall a fixed number of cycles
 * after the stop bit's rise was sampled, 100 us cells, and checks of the
 * line in their high parts. A failed check abandons the packet, the line
 * already released.
 */
void KbdA9M::transmit(const uint8_t *data, unsigned int len, unsigned int start_cycles,
		      unsigned int end_cycles)
{
	m_collision = true;
	m_tx_end = end_cycles;

	Sim::time_ps_t f = m_rise + cyc(start_cycles + m_config.tlt_extra);
	unsigned int bits = 1 + 8 * len;
	unsigned int n = 0;

	m_tx[n++] = { f - cyc(TX_PRESTART_AT), TX_PRESTART, m_t_clear };
	for (unsigned int j = 0; j < bits; j++) {
		Sim::time_ps_t fj = f + cyc(TX_CELL * j);
		bool one = j == 0 || ((data[(j - 1) / 8] >> (7 - (j - 1) % 8)) & 1);
		bool last = j == bits - 1;

		m_tx[n++] = { fj, TX_PULL, 0 };
		m_tx[n++] = { fj + cyc(one ? TX_LOW_1 : TX_LOW_0), TX_RELEASE, 0 };
		if (one)
			m_tx[n++] = { fj + cyc(TX_CHECK_A), TX_CHECK_LOW, 0 };
		if (!last) {
			m_tx[n++] = { fj + cyc(TX_CHECK_B), TX_CHECK_LOW, 0 };
			m_tx[n++] = { fj + cyc(TX_CHECK_T), TX_CHECK_FALL, fj + cyc(TX_T_CLEAR) };
		}
	}
	Sim::time_ps_t fs = f + cyc(TX_CELL * bits);
	m_tx[n++] = { fs, TX_PULL, 0 };
	m_tx[n++] = { fs + cyc(TX_STOP), TX_RELEASE, 0 };
	m_tx[n++] = { fs + cyc(TX_STOP), TX_DONE, 0 };
	TDL_ASSERT(n <= MAX_TX_EVENTS);

	m_tx_count = n;
	m_tx_next = 0;
	at(m_tx[0].at, ST_TX);
}

void KbdA9M::tx_event()
{
	const TxEvent *e = &m_tx[m_tx_next++];

	switch (e->action) {
	case TX_PULL:
		pull(true);
		break;
	case TX_RELEASE:
		pull(false);
		break;
	case TX_CHECK_LOW:
		if (!line()) {
			tx_end(false);
			return;
		}
		break;
	case TX_PRESTART:
		if (fell_since(e->since)) {
			/* Nothing driven yet */
			m_tx_count = m_tx_next = 0;
			m_stats.collisions++;
			poll_at(now() + cyc(TX_PRESTART_AT + TX_PRESTART_POLL));
			return;
		}
		break;
	case TX_CHECK_FALL:
		if (fell_since(e->since)) {
			tx_end(false);
			return;
		}
		break;
	case TX_DONE:
		tx_end(true);
		return;
	}
	at(m_tx[m_tx_next].at, ST_TX);
}

void KbdA9M::tx_end(bool whole)
{
	pull(false);
	m_tx_count = m_tx_next = 0;
	if (!whole) {
		m_stats.collisions++;
		poll_at(now() + cyc(TX_ABORT_POLL));
		return;
	}
	m_collision = false;
	m_stats.replies++;
	/* Talk R0's keys leave the FIFO only once sent */
	if ((m_cmd & 0x0f) == 0xc) {
		m_fifo_head = (m_fifo_head + m_tx_keys) % FIFO_SIZE;
		m_fifo_count -= m_tx_keys;
		m_pending = m_fifo_count > 0;
		/* Drained: the FIFO starts over ($787) */
		if (!m_fifo_count)
			m_fifo_head = m_fifo_used = 0;
	}
	poll_at(now() + cyc(m_tx_end));
}
