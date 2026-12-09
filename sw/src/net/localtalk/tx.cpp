/*
 * LocalTalk send (tx.h)
 */
#include "tdl_common.h"
#include "tdl_pio_rp2040.h"
#include "tdl_timer.h"

#include "llap.h"
#include "frame.h"
#include "tx.h"

/* Generated */
#include "tx.pio.h"

/* The program's cycles a bit */
#define TX_CYCLES		8

/* A word's time, 21.7 us, in 1/128 us */
#define WORD_US128		2778u

/* Samples a second: two a bit */
#define SAMPLE_RATE		(2 * BIT_RATE)

/* The frame's parts, in bit cells */
#define SYNC_ON_CELLS		2	/* 1 at least */
#define SYNC_OFF_CELLS		3	/* more than 2 */
#define LEAD_ONES		4	/* for the SCC to lock on */
#define TRAIL_ONES		15
/* An answer: the driver stays off this many samples first (17.4 us), on top of the 6.5 us
 * or so it takes to see the Mac's last change was the last. The Mac's driver may go off
 * as late as that, and its receiver is back 13 us after.
 */
#define ANSWER_DELAY		8

using namespace Tdl;

namespace Lt {

	static const Pio::Program s_program = TDL_PIO_PROGRAM(lt_tx);

	void TDL_RAM_FUNC(Encoder::start)(unsigned int pair, const uint8_t *packet,
					  unsigned int len, Lead lead)
	{
		m_on = Tx::enable(pair);
		m_level = Tx::DATA;
		m_packet = packet;
		m_len = len;
		m_index = 0;
		m_bit = 0;
		m_run = 0;
		m_stuff = false;
		m_crc = 0xffff;
		m_second = false;
		m_samples = 0;
		if (lead == Lead_Sync) {
			m_lead_on = 2 * SYNC_ON_CELLS;
			m_flags = SYNC_FLAGS;
			next(Part_Lead, 2 * (SYNC_ON_CELLS + SYNC_OFF_CELLS));
		} else {
			m_lead_on = 0;
			m_flags = ANSWER_FLAGS;
			next(Part_Lead, ANSWER_DELAY);
		}
	}

	void TDL_RAM_FUNC(Encoder::next)(Part part, unsigned int count)
	{
		m_part = part;
		m_count = count;
	}

	/* Return the next bit that goes on the line, or -1 at the end */
	int TDL_RAM_FUNC(Encoder::bit)()
	{
		for (;;) {
			switch (m_part) {
			case Part_Ones:
				if (m_count--)
					return 1;
				next(Part_Flags, 8 * m_flags);
				break;
			case Part_Flags:
				if (m_count--)
					return (0x7e >> (7 - m_count % 8)) & 1;
				next(Part_Packet, 0);
				break;
			case Part_Packet: {
				if (m_stuff) {
					m_stuff = false;
					m_run = 0;
					return 0;
				}
				if (m_index == m_len + 2) {
					next(Part_Close, 8);
					break;
				}
				if (!m_bit) {
					if (m_index < m_len) {
						m_byte = m_packet[m_index];
						m_crc = fcs_byte(m_crc, m_byte);
					} else if (m_index == m_len) {
						/* The FCS, its low byte first */
						m_crc = ~m_crc;
						m_byte = m_crc;
					} else {
						m_byte = m_crc >> 8;
					}
				}

				int b = (m_byte >> m_bit) & 1;

				if (++m_bit == 8) {
					m_bit = 0;
					m_index++;
				}
				m_run = b ? m_run + 1 : 0;
				if (m_run == 5)
					m_stuff = true;
				return b;
			}
			case Part_Close:
				if (m_count--)
					return (0x7e >> (7 - m_count % 8)) & 1;
				next(Part_Trail, TRAIL_ONES);
				break;
			case Part_Trail:
				if (m_count--)
					return 1;
				next(Part_End, 0);
				break;
			default:
				return -1;
			}
		}
	}

	/* Return the next sample, or ~0 at the end. FM0: the line changes at each cell's
	 * start, and in its middle for a 0.
	 */
	uint32_t TDL_RAM_FUNC(Encoder::sample)()
	{
		if (m_second) {
			m_second = false;
			return m_next;
		}
		if (m_part == Part_Lead) {
			if (m_count) {
				/* The sync pulse: the driver on, the line low; then off */
				uint32_t s = m_lead_on ? m_on : 0;

				if (m_lead_on)
					m_lead_on--;
				m_count--;
				return s;
			}
			next(Part_Idle, 2);
		}
		if (m_part == Part_Idle) {
			if (m_count) {
				m_count--;
				return m_on | m_level;
			}
			next(Part_Ones, LEAD_ONES);
		}

		int b = bit();

		if (b < 0)
			return ~0u;
		m_level ^= Tx::DATA;

		uint32_t first = m_on | m_level;

		if (!b)
			m_level ^= Tx::DATA;
		m_next = m_on | m_level;
		m_second = true;
		return first;
	}

	/* Three bits a sample, the first sample in bits 2-0. After the end, the rest of the
	 * word is 0: the driver off.
	 */
	bool TDL_RAM_FUNC(Encoder::word)(uint32_t *w)
	{
		uint32_t out = 0;
		unsigned int i;

		for (i = 0; i < Tx::WORD_SAMPLES; i++) {
			uint32_t s = sample();

			if (s == ~0u)
				break;
			out |= s << 3 * i;
		}
		m_samples += i;
		if (!i)
			return false;
		*w = out;
		return true;
	}

	Tx::Tx()
		: m_pio(), m_sm(0), m_txd_pin(0), m_started(false), m_irq(nullptr), m_enc(),
		  m_done(true), m_words(0), m_t0(0), m_on_us(0), m_starved(0)
	{
	}

	void TDL_RAM_FUNC(Tx::irq)(void *ctx, int id)
	{
		static_cast<Tx *>(ctx)->feed();
	}

	/* The receivers' block, its other interrupt line */
	void Tx::start(unsigned int txd_pin)
	{
		m_pio = Pio::block(1);
		m_txd_pin = txd_pin;
		m_sm = Pio::claim_sm(m_pio, true);

		unsigned int offset = Pio::add_program(m_pio, &s_program);
		Pio::Config c = Pio::default_config(&s_program, offset);

		Pio::config_out_pins(&c, txd_pin, 3);
		Pio::config_clkdiv(&c, (float)Pio::sys_clk_hz() / (BIT_RATE * TX_CYCLES));
		Pio::config_out_shift(&c, true, false, 3 * WORD_SAMPLES);
		Pio::config_fifo_join(&c, Pio::JOIN_TX);
		Pio::sm_init(m_pio, m_sm, offset, &c);
		/* X = 0: what an empty FIFO reads as, all low */
		Pio::sm_exec(m_pio, m_sm, Pio::encode_set(Pio::SET_X, 0));
		Pio::sm_set_pindirs(m_pio, m_sm, txd_pin, 3, true);

		m_irq = new InterruptPio(m_pio, 1);
		m_irq->set_callback(irq, this, 0);
		m_irq->enable();
		Pio::sm_set_enabled(m_pio, m_sm, true);
		m_started = true;
	}

	void Tx::give_pads(unsigned int pair)
	{
		Pio::gpio_init(m_pio, m_txd_pin);
		Pio::gpio_init(m_pio, m_txd_pin + 1 + pair);
	}

	void Tx::take_pads(unsigned int pair)
	{
		Pio::gpio_release(m_pio, m_txd_pin + 1 + pair);
		Pio::gpio_release(m_pio, m_txd_pin);
	}

	static inline uint32_t samples_us(unsigned int samples)
	{
		return ((uint64_t)samples * 1000000 + SAMPLE_RATE / 2) / SAMPLE_RATE;
	}

	/* The last word is in the FIFO: the driver goes off on_us after the start */
	void TDL_RAM_FUNC(Tx::finish)(uint32_t on_us)
	{
		m_done = true;
		m_on_us = on_us;
		Pio::set_irq_source(m_pio, 1, Pio::src_tx_not_full(m_sm), false);
	}

	/* Put the first word in the FIFO, start the state machine on it, and leave the rest
	 * to the interrupt
	 */
	void TDL_RAM_FUNC(Tx::send)(unsigned int pair, const uint8_t *packet, unsigned int len,
				    Lead lead)
	{
		uint32_t w;

		m_enc.start(pair, packet, len, lead);
		m_done = false;
		m_words = 0;
		if (m_enc.word(&w)) {
			Pio::sm_put(m_pio, m_sm, w);
			m_words++;
		}
		Pio::sm_restart(m_pio, m_sm);
		m_t0 = timer_now_us();
		Pio::set_irq_source(m_pio, 1, Pio::src_tx_not_full(m_sm), true);
	}

	/* Refill the FIFO, from the interrupt */
	void TDL_RAM_FUNC(Tx::feed)()
	{
		uint32_t w;

		if (m_done) {
			Pio::set_irq_source(m_pio, 1, Pio::src_tx_not_full(m_sm), false);
			return;
		}
		/* Late: the FIFO ran out, and the driver is off. The rest would be a piece
		 * of a frame.
		 */
		if (timer_now_us() - m_t0 > (m_words * WORD_US128) >> 7) {
			m_starved++;
			finish(samples_us(m_words * WORD_SAMPLES));
			return;
		}
		while (!Pio::sm_tx_full(m_pio, m_sm)) {
			if (!m_enc.word(&w)) {
				finish(samples_us(m_enc.samples()));
				return;
			}
			Pio::sm_put(m_pio, m_sm, w);
			m_words++;
		}
	}

	bool TDL_RAM_FUNC(Tx::busy)() const
	{
		if (!m_done)
			return true;
		return timer_now_us() - m_t0 <= ((m_words + 1) * WORD_US128) >> 7;
	}

} /* namespace Lt */
