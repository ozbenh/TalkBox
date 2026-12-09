/*
 * The ADB engine (adb_engine.h)
 */
#include <cstring>

#include "tdl_common.h"
#include "tdl_core.h"
#include "tdl_timer.h"

#include "adb_engine.h"

/* Durations of attentions and resets in us */
#define ATTENTION_MIN		500
#define ATTENTION_MAX		1500	/* up to 2 ms: neither (glitch ? TBD...) */
#define RESET_MIN		2000

/* Number of "still low" words that make a reset (about 2 ms) */
#define RESET_STILL_LOWS	4

/* Duration limits of a bit's low and high in us. A shorter level is a glitch, a
 * longer one isn't a bit. In a data frame, a longer high ends the frame.
 */
#define BIT_LEVEL_MIN		20
#define BIT_LEVEL_MAX		100

/* Duration limits of a command's stop bit in us. A device asking for service
 * holds it low longer (an SRQ). If it is out of range, the engine gives up the
 * command and cancels the reply it armed.
 */
#define STOP_MIN		50
#define STOP_MAX		400

/* Our SRQ: held until this long after the stop bit's fall */
#define SRQ_LEN			300

/* Standard duration of a bit */
#define BIT_CELL		100

/* A reply deadline */
#define REPLY_DEADLINE(_tlt, _rbits) ( 				\
	BIT_LEVEL_MAX +			/* Bit 8 high */	\
	STOP_MAX +			/* STOP bit */		\
	(_tlt) +			/* Tlt duration */	\
	(_rbits) * BIT_CELL +		/* Reply bits */	\
	500)				/* Margin */

/* Listen data: a start bit, 2 to 8 bytes, a stop bit */
#define LISTEN_MIN_BITS		(1 + (2*8) + 1)
#define LISTEN_MAX_BITS		(1 + (8*8) + 1)

/* We generate Tlt with a random component: 160 to 220 us, in steps of 2
 * (formula is Tlt = TLT_MIN + 2 * (rand % TLT_STEPS))
 */
#define TLT_MIN			160
#define TLT_STEPS		31

/* Talk R3's first byte bit definitions
 *
 * We always set R3_NO_EXCEPTION
 */
#define R3_0_NO_EXCEPTION	0x40
#define R3_0_SRQ_ENABLE		0x20

/* Listen R3's second byte */
#define R3_1_SET_ADDRESS	0x00	/* address and SRQ enable */
#define R3_1_SELF_TEST		0xff	/* a Flush, as Apple's keyboards */
#define R3_1_MOVE_IF_ACTIVATOR	0xfd	/* not decided: ignored */
#define R3_1_MOVE		0xfe	/* if no collision */

/* The shared atomic word: each device has a ready bit in the low
 * half which we read to know there's something valid in r0 (and
 * generate SRQ if needed), and reset a bit in the high half which
 * we set to indicate to the device that the bus has been reset.
 *
 * We clear the ready bit when r0 has been sent. The device will not
 * put a new value in r0 until that has happened. We also clear it on
 * flush and reset.
 */
#define SBITS_READY_MASK	0xffffu
#define SBITS_RESET_SHIFT	16

namespace Adb {

	typedef LineDriverPio Line;

	Engine::Engine(LineDriverPio *line)
		: m_state(State_WaitAttention), m_line(line), m_devs(), m_count(0), m_stats(),
		  m_bits(0), m_srq_enabled(0), m_last_rx_word(Line::RX_STILL_HIGH),
		  m_still_lows(0), m_still_us(0), m_cmd(0), m_nbits(0), m_frame_bad(false),
		  m_targets(0), m_reg(0), m_data(),
		  m_talking(nullptr), m_talk_reg(0), m_deadline(0), m_talk_bits(0), m_srq_on(0),
		  m_alarm(Alarm_None), m_tx_fault(false), m_started(false), m_bus_up(false)
	{
		TDL_ASSERT(!line->m_engine);
		line->m_engine = this;
	}

	void Engine::add(Device *dev)
	{
		/* We don't allow adding after starting. Easy to fix if
		 * needed (and that would allow us to get rid of m_started
		 */
		TDL_ASSERT(!m_started && m_count < MAX_DEVICES && !dev->m_bits);

		/* We just append devices, there is no remove() for now, if
		 * we ever support "hotplug" of some sort, we'll need to find
		 * a free slot
		 */
		dev->m_index = m_count;

		/* The device gets a pointer to our shared word */
		dev->m_bits = &m_bits;
		m_devs[m_count++] = dev;

		/* A device starts with SRQ enabled */
		m_srq_enabled |= 1u << dev->m_index;
	}

	void Engine::start()
	{
		/* Start the engine */
		m_started = true;
		m_line->start();
	}

	/* For use by the simulator */
	void Engine::clear_tx_fault()
	{
		m_tx_fault = false;
		Tdl::compiler_barrier();
	}

	/* A Flush: the device's R0 dropped and its reset bit set atomically */
	void Engine::do_flush(Device *d)
	{
		unsigned int i = d->m_index;

		m_bits.update([i](uint32_t &v) { v = (v & ~(1u << i)) |
					1u << (SBITS_RESET_SHIFT + i); });
	}

	/* A Reset: first do a Flush then restore the device state to default */
	void Engine::do_reset(Device *d)
	{
		d->reset_state();
		m_srq_enabled |= 1u << d->m_index;
		do_flush(d);
	}

	/* Called whenever we need to stop asserting SRQ (if we are) */
	void Engine::end_srq()
	{
		if (m_srq_on)
			m_line->srq_stop();
		m_srq_on = 0;
	}

	/* Stop the transmitter (and cancel alarms) */
	void Engine::stop_tx()
	{
		m_line->tx_cancel();
		end_srq();
		if (m_alarm != Alarm_None)
			m_line->alarm_cancel();
		m_alarm = Alarm_None;
	}

	/* If we are talking, give up. Called for all sort of conditions where
	 * we want to abort a response (line went idle, an unexpected low, ...)
	 */
	void Engine::cancel_talk(AbortReason why)
	{
		if (!m_talking)
			return;
		stop_tx();
		m_talking = nullptr;
		m_stats.cancels++;
		event(Event_Cancel, why);
	}

	/* Record a timestamp in the flight recorder */
	void Engine::time_stamp()
	{
		uint32_t now = m_line->now_us();

		m_rec.record(m_state, Recorder::REC_TIME_LO, now & 0xffff);
		m_rec.record(m_state, Recorder::REC_TIME_HI, now >> 16);
	}

	/* Ask the line driver for an alarm (or call now) */
	void Engine::set_alarm(uint32_t at)
	{
		if (m_line->alarm_at(at))
			alarm();
	}

	/* Nobody listening any more... called on bus reset */
	void Engine::bus_down(unsigned int why)
	{
		if (m_bus_up)
			event(Event_Bus, why);
		m_bus_up = false;
	}

	/* We dected a bus reset: Note this also cancels any talk reply */
	void Engine::bus_reset()
	{
		m_stats.resets++;
		bus_down(0);
		m_talking = nullptr;
		stop_tx();
		for (unsigned int i = 0; i < m_count; i++)
			do_reset(m_devs[i]);
		event(Event_Reset, 0);
		m_state = State_WaitAttention;
	}

	/* RX machinery, this is where most of the magic happens ... */
	void Engine::rx_word(uint32_t word)
	{
		State prev_state = m_state;
		bool was_high = Line::rx_level(word);
		bool still = Line::rx_still(word);
		uint32_t us = Line::rx_us(word);

		/* A word reports the same level as the last word only if the last word was a
		 * "still" one. Anything else means the receiver lost words.
		 */
		bool same = was_high == Line::rx_level(m_last_rx_word);
		if (same != Line::rx_still(m_last_rx_word)) {
			m_stats.lost_words++;
			event(Event_LostWord);
			if (m_state != State_Reset)
				m_state = State_WaitAttention;
		}
		m_last_rx_word = word;

		/* Dispatch based on which event happened on the line */
		if (word == Line::RX_STILL_HIGH) {
			still_high();
		} else if (word == Line::RX_STILL_LOW) {
			still_low();
		} else if (was_high) {
			/* A low starts: count its "still low" words afresh */
			m_still_lows = 0;
			m_still_us = 0;
			high_ended(us);
		} else {
			/* A high starts */
			low_ended(word);
		}

		/* Our SRQ belongs to State_AfterCommand only, from command() to the SRQ
		 * alarm. End it whenever the engine leaves that state, whatever the reason.
		 * For example, a host that stalls in bit 8's high makes still_high() leave it
		 * before high_ended() sets the alarm, and srq would then hold the stop bit low
		 * until it becomes a bus reset. We have never seen a host do this, the race is only
		 * theoretical.
		 */
		if (m_state != State_AfterCommand)
			end_srq();

		/* And record */
		uint32_t rec_us = still || us == UINT32_MAX ? 0 : us > 0xffff ? 0xffff : us;
		m_rec.record(prev_state, Recorder::REC_RX,
			     (uint32_t)(!still && us == UINT32_MAX) << 18 | (uint32_t)still << 17 |
			     (uint32_t)was_high << 16 | rec_us);
	}

	/* A high outlasted the short limit, so the transaction is over and rx has removed its
	 * limit for highs. During our own reply, only a fault gives such a high: the transmitter
	 * pulls the line low at least every 100 us, and the receiver didn't see it. Keep the
	 * reply going, so that the self-check in tx_done() catches the fault.
	 */
	void Engine::still_high()
	{
		if (m_state != State_Reset && !(m_state == State_Talk && m_talking)) {
			listen_end();
			cancel_talk(Abort_Idle);
			m_state = State_WaitAttention;
		}
		time_stamp();
	}

	/* Handle a "still low" word, which the receiver sends each time a low outlasts the
	 * short limit.
	 *
	 * There are a few cases of this:
	 *  - A succession of enough of these -> bus reset
	 *  - An attention (the first word is a still low, followed by a normal low->high),
	 *    so on the fist of those still low, we put the high limit back to "short" to
	 *    prepare for a transaction.
	 *  - Something bogus...
	 *
	 * In any case, at the first one, we also terminate any data frame in progress, since
	 * there is no way a bit could have lasted this long.
	 */
	void Engine::still_low()
	{
		time_stamp();
		if (m_state == State_Reset)
			return;
		m_still_lows++;
		m_still_us += Line::SHORT_LIMIT + Line::RX_LOW_OFFSET;
		if (m_still_lows == 1) {
			m_line->set_high_limit_short();
			listen_end();
			if (m_state == State_Listen || m_state == State_Talk ||
			    m_state == State_Ignore)
				m_state = State_WaitAttention;
		}
		if (m_still_lows == RESET_STILL_LOWS) {
			bus_reset();
			m_line->set_low_limit_long();
			m_state = State_Reset;
		}
	}

	/* Handle the end of a low, when the line rises. Add the time of any "still low" words
	 * to get the whole low, then decide what it was: a reset, an attention or a bit.
	 */
	void Engine::low_ended(uint32_t word)
	{
		/* We were resetting already, just move on */
		if (m_state == State_Reset) {
			/* The reset is over */
			m_line->set_low_limit_short();
			m_state = State_WaitAttention;
			return;
		}

		/* Accumulate the low time. Note, it *can* potentially be UINT32_MAX
		 * in case we hit the long limit when racing with a reset and the high
		 * is shorter than the engine latency, so let's make sure we don't
		 * wrap
		 */
		uint32_t us = Line::rx_us(word);
		if (us != UINT32_MAX)
			us += m_still_us;
		m_still_lows = 0;
		m_still_us = 0;

		/* This is a new reset that wasn't detected in still_low() */
		if (us >= RESET_MIN) {
			bus_reset();
			return;
		}

		/* Weird case: A low longer than an attention and shorter than a reset
		 * TBD: Should we just treat anything smaller than a reset as an
		 * attention instead ? ...
		 */
		if (us > ATTENTION_MAX) {
			m_stats.odd_lows++;
			cancel_talk(Abort_OddLow);
			event(Event_OddLow);
			m_state = State_WaitAttention;
			return;
		}

		/* Now this looks like an attention. End any ongoing frame, and prepare
		 * for receiving a sync
		 */
		if (us >= ATTENTION_MIN) {
			/* Complete any pending listen */
			listen_end();
			/* Cancel any pending talk */
			cancel_talk(Abort_Attention);

			/* And we are rolling ... */
			m_stats.attentions++;
			m_state = State_Sync;
			time_stamp();
			return;
		}

		/* The current bit is a one if the low was smaller than BIT_ONE_MAX
		 * TBD: it should be much smaller than that, maybe we should have a
		 * bit of hysteresis in our 1 vs 0 detection and abort with bad bits
		 * when too close to 50/50
		 */
		bool one = us < BIT_ONE_MAX;
		/* Make sure we are within reasonably boundaries */
		bool bit_ok = us >= BIT_LEVEL_MIN && us <= BIT_LEVEL_MAX;

		/* And here's the "low" side of our state state machine. We do most
		 * things on lows...
		 */
		switch (m_state) {
		case State_Sync:
			/* We were waiting for a sync (which is a high), so a low
			 * A low before the sync's high ended means we lost a word
			 */
			m_stats.decode_errors++;
			event(Event_DecodeError, Abort_Sync);
			m_state = State_WaitAttention;
			break;

		case State_Command:
			/* We are getting a command */
			if (!bit_ok) {
				give_up(Abort_Bit);
				break;
			}
			m_cmd = m_cmd << 1 | one;
			if (++m_nbits == 8)
				command(m_cmd);
			break;

		case State_AfterCommand:
			/* The stop bit */
			if (us < STOP_MIN || us > STOP_MAX) {
				give_up(Abort_Stop);
				break;
			}
			m_nbits = 0;
			m_frame_bad = false;
			if (m_talking)
				m_state = State_Talk;
			else if (m_targets && decode_cmd(m_cmd) == Cmd_Listen)
				m_state = State_Listen;
			else
				m_state = State_Ignore;
			memset(m_data, 0, sizeof(m_data));
			break;

		case State_Listen:
			if (!bit_ok)
				m_frame_bad = true;
			if (m_nbits < 8 * sizeof(m_data) && one)
				m_data[m_nbits / 8] |= 0x80 >> (m_nbits % 8);
			m_nbits++;
			break;

		case State_Talk:
		case State_Ignore:
			m_nbits++;
			break;

		case State_WaitAttention:
		case State_Reset:
			break;
		}
	}

	void Engine::high_ended(uint32_t us)
	{
		switch (m_state) {
		case State_Sync:
			m_state = State_Command;
			m_cmd = 0;
			m_nbits = 0;
			break;

		case State_Command:
			if (us < BIT_LEVEL_MIN || us > BIT_LEVEL_MAX)
				give_up(Abort_Bit);
			break;

		case State_AfterCommand:
			/* Bit 8's high, over at the stop bit's fall */
			if (us < BIT_LEVEL_MIN || us > BIT_LEVEL_MAX) {
				give_up(Abort_Bit);
				break;
			}
			if (m_srq_on) {
				/* srq holds the stop bit low since its fall: end it
				 * SRQ_LEN from now. An armed reply's Tlt then counts
				 * from our release
				 */
				m_stats.srqs++;
				m_alarm = Alarm_SRQ;
				set_alarm(m_line->now_us() + SRQ_LEN);
				event(Event_SRQ, m_srq_on);
			}
			break;

		case State_Listen:
			if (m_nbits && us < BIT_LEVEL_MIN)
				m_frame_bad = true;
			/* Fall through */
		case State_Talk:
		case State_Ignore:
			/* Past the data's stop bit (Tlt comes before any bit) */
			if (m_nbits && us > BIT_LEVEL_MAX) {
				listen_end();
				m_state = State_WaitAttention;
			}
			break;

		default:
			break;
		}
	}

	/* Give up the command being decoded, and the reply armed for it */
	void Engine::give_up(AbortReason why)
	{
		m_stats.decode_errors++;
		event(Event_DecodeError, why);
		cancel_talk(why);
		m_state = State_WaitAttention;
	}

	/* A data frame is over. Listen data to ours goes to the devices at the
	 * command's address if it is well formed: a start bit, 2 to 8 whole bytes,
	 * a stop bit 0
	 */
	void Engine::listen_end()
	{
		if (m_state != State_Listen)
			return;

		unsigned int n = m_nbits - 2;
		bool ok = !m_frame_bad && m_nbits >= LISTEN_MIN_BITS &&
			m_nbits <= LISTEN_MAX_BITS &&
			!(n % 8) && (m_data[0] & 0x80) &&
			!(m_data[(m_nbits - 1) / 8] & (0x80 >> ((m_nbits - 1) % 8)));
		if (ok) {
			uint8_t bytes[Device::MAX_LEN];
			for (unsigned int i = 0; i < n / 8; i++)
				bytes[i] = m_data[i] << 1 | m_data[i + 1] >> 7;
			do_listen(bytes, n / 8);
		} else {
			m_stats.listen_errors++;
			event(Event_ListenError);
		}
	}

	/* Match address against our devices, return the first match
	 * and a bitmap of all the matches
	 */
	Device * Engine::match_address(unsigned int address, uint32_t *all) const
	{
		Device *ret = nullptr;
		uint32_t mask = 0;

		for (unsigned int i = 0; i < m_count; i++)
			if (m_devs[i]->m_address == address) {
				if (!ret)
					ret = m_devs[i];
				mask |= 1u << i;
			}
		*all = mask;
		return ret;
	}

	/* At bit 8's rise: what to do is decided now, the reply armed */
	void Engine::command(uint8_t cmd_byte)
	{
		AdbCommand cmd;
		Device *target;
		uint8_t addr;

		m_stats.commands++;
		if (!m_bus_up) {
			m_bus_up = true;
			event(Event_Bus, 1);
		}

		/* Decode command, match address, set some state */
		cmd = decode_cmd(cmd_byte, &addr, &m_reg);
		target = match_address(addr, &m_targets);
		if (target)
			event(Event_Command, target->m_index << 8 | cmd_byte);
		m_state = State_AfterCommand;
		m_talking = nullptr;

		/* Act upn the command */
		switch(cmd) {
		case Cmd_SendReset:
			/* SendReset should never be received according to the spec,
			 * the ADB controller turns it into a bus reset. Just in case,
			 * we are going to reset just the targetted device(s), just like
			 * Apple's keyboard seems to do which seems to be a spec
			 * violation but...
			 */
			for (unsigned int i = 0; i < m_count; i++)
				if (m_targets & (1u << i))
					do_reset(m_devs[i]);
			event(Event_Reset, 1);
			break;
		case Cmd_Flush:
			for (unsigned int i = 0; i < m_count; i++) {
				if (m_targets & (1u << i)) {
					do_flush(m_devs[i]);
					event(Event_Flush, i);
				}
			}
			break;
		case Cmd_Talk:
			if (target && do_talk(target, m_reg)) {
				m_talking = target;
				m_talk_reg = m_reg;
			}
			break;
		case Cmd_Listen:
			break;
		default:
			/* Reserved, do nothing */
			m_targets = 0;
			break;
		}

		/* An SRQ for any of ours with an R0 ready and SRQ enabled, but those
		 * at the address of a Talk: srq holds the stop bit from its fall. Too
		 * late if the receiver has seen the stop bit's rise already (bit 8's
		 * high and the stop bit's low are waiting): srq would take the next
		 * fall for it
		 */
		m_srq_on = 0;
		if (!m_tx_fault)
			m_srq_on = m_bits.load() & SBITS_READY_MASK &
				m_srq_enabled & ~(cmd == Cmd_Talk ? m_targets : 0);
		if (m_srq_on) {
			m_line->srq_start();
			if (m_line->rx_backlog() >= 2) {
				end_srq();
				m_stats.late_arms++;
				event(Event_LateArm);
			}
		}

		if (m_talking) {
			m_alarm = Alarm_Deadline;
			set_alarm(m_deadline);
		}
	}

	bool Engine::do_talk(Device *d, unsigned int reg)
	{
		const uint8_t *data;
		uint8_t r3[2];
		unsigned int len;

		if (m_tx_fault)
			return false;
		switch (reg) {
		case 0:
			/* Acquire: the stage was copied before its ready bit was set */
			if (!m_bits.read_bit(d->m_index, std::memory_order_acquire))
				return false;
			data = d->m_r0.data;
			len = d->m_r0.len;
			break;
		case 1:
		case 2:
			data = d->m_regs[reg - 1].data;
			len = d->m_regs[reg - 1].len;
			if (!len)
				return false;
			break;
		default:
			/* The other devices of ours at its address don't answer, as
			 * if they had collided with it
			 */
			for (unsigned int i = 0; i < m_count; i++)
				if (m_targets & (1u << i))
					m_devs[i]->m_collided = m_devs[i] != d;
			r3[0] = R3_0_NO_EXCEPTION |
				(d->m_srq_enabled ? R3_0_SRQ_ENABLE : 0) |
				(Tdl::rand32() & 0xf);
			r3[1] = d->m_handler;
			data = r3;
			len = 2;
			break;
		}
		unsigned int tlt = TLT_MIN + 2 * (Tdl::rand32() % TLT_STEPS);
		m_line->tx_send(data, len, tlt);

		/* Too late if the receiver has seen the stop bit's rise already
		 * (bit 8's high and the stop bit's low are waiting): the
		 * transmitter would take the next fall for it
		 */
		if (m_line->rx_backlog() >= 2) {
			m_line->tx_cancel();
			m_stats.late_arms++;
			event(Event_LateArm);
			return false;
		}
		m_talk_bits = len * 8 + 2;
		m_deadline = m_line->now_us() + REPLY_DEADLINE(tlt, m_talk_bits);
		event(Event_Arm, d->m_index << 9 | reg << 7 | tlt / 2);
		return true;
	}

	/* Listen data, well formed, to the devices at the command's address, as on
	 * the bus
	 */
	void Engine::do_listen(const uint8_t *data, unsigned int len)
	{
		for (unsigned int i = 0; i < m_count; i++) {
			if (!(m_targets & (1u << i)))
				continue;
			Device *d = m_devs[i];
			if (m_reg == 3)
				handle_r3(d, data);
			else
				d->write_reg_irq(m_reg, data, len);
			event(Event_Listen, i << 8 | m_reg);
		}
	}

	void Engine::handle_r3(Device *d, const uint8_t *data)
	{
		switch (data[1]) {
		case R3_1_SET_ADDRESS:
			d->m_address = data[0] & 0xf;
			d->m_srq_enabled = data[0] & R3_0_SRQ_ENABLE;
			if (d->m_srq_enabled)
				m_srq_enabled |= 1u << d->m_index;
			else
				m_srq_enabled &= ~(1u << d->m_index);
			break;
		case R3_1_MOVE:
			if (!d->m_collided)
				d->m_address = data[0] & 0xf;
			break;
		case R3_1_SELF_TEST:
			do_flush(d);
			break;
		case R3_1_MOVE_IF_ACTIVATOR:
			break;
		default:
			d->change_handler_irq(data[1]);
			break;
		}
	}

	void Engine::tx_result(uint32_t result)
	{
		State state = m_state;
		Device *d = m_talking;

		m_talking = nullptr;
		if (d)
			tx_done(d, result);
		m_rec.record(state, Recorder::REC_TX, m_talk_bits << 12 | (result & 0xfff));
	}

	void Engine::tx_done(Device *d, uint32_t result)
	{
		if (m_alarm == Alarm_Deadline) {
			m_line->alarm_cancel();
			m_alarm = Alarm_None;
		}
		if (result == Line::TX_DONE) {
			if (m_state == State_Talk && !m_nbits) {
				/* Sent, but the receiver saw none of its lows: a
				 * hardware fault. Taken as not sent
				 */
				m_stats.self_check++;
				m_tx_fault = true;
				event(Event_SelfCheck);
			} else {
				m_stats.replies++;
				/* Release: the stage is the poller's again */
				if (m_talk_reg == 0)
					m_bits.clear_bit(d->m_index, std::memory_order_release);
			}
		} else {
			m_stats.collisions++;
			if (m_talk_reg == 3)
				d->m_collided = true;
			m_line->tx_cancel();
		}
	}

	void Engine::alarm()
	{
		State state = m_state;
		unsigned int what = m_alarm;

		switch (m_alarm) {
		case Alarm_SRQ:
			end_srq();
			m_alarm = Alarm_None;
			if (m_talking) {
				m_alarm = Alarm_Deadline;
				set_alarm(m_deadline);
			}
			break;
		case Alarm_Deadline:
			/* The reply is given up, an R0 stays ready. Once it has
			 * started (the stop bit seen), never; before, the stop bit is
			 * held low, a reset under way: a cancel
			 */
			m_alarm = Alarm_None;
			if (m_state == State_Talk)
				m_stats.deadlines++;
			cancel_talk(Abort_Deadline);
			break;
		}
		m_rec.record(state, Recorder::REC_ALARM, what);
	}
};
