/*
 * LocalTalk receive (rx.h)
 */
#include "tdl_common.h"
#include "tdl_gpio.h"
#include "tdl_pio_rp2040.h"
#include "tdl_timer.h"

#include "engine.h"
#include "llap.h"
#include "rx.h"

/* Generated */
#include "rx.pio.h"

/* The program's cycles a bit */
#define RX_CYCLES		32

/* The PIO's words: 8 cells' levels in 31-24 (the rest zero), and the two markers */
#define RX_START		0x00000001u
#define RX_END			0xffffffffu

using namespace Tdl;

namespace Lt {

	static const Pio::Program s_program = TDL_PIO_PROGRAM(lt_rx);

	Rx::Rx()
		: m_engine(nullptr), m_pio(), m_sm(0), m_offset(0), m_pins(), m_config(), m_pair(0),
		  m_irq(nullptr), m_level(1), m_active(false), m_last_start(0), m_last_end(0),
		  m_deframer()
	{
	}

	/* Turn one word from the PIO into bits for the Deframer. FM0: a cell whose level
	 * differs from the one before is a 1.
	 */
	void TDL_RAM_FUNC(Rx::word)(uint32_t w)
	{
		if (w == RX_START) {
			/* The line was high until now */
			m_level = 1;
			m_active = true;
			m_last_start = timer_now_us();
			m_deframer.start();
		} else if (w == RX_END) {
			if (!m_active)
				return;
			m_active = false;
			m_last_end = timer_now_us();
			m_engine->burst_end(m_deframer.end());
		} else if (m_active) {
			uint32_t levels = w >> 24;
			uint32_t bits = (levels ^ (levels << 1 | m_level)) & 0xff;

			m_level = levels >> 7;
			m_deframer.bits(bits);
		}
	}

	void TDL_RAM_FUNC(Rx::pio_irq)(void *ctx, int id)
	{
		Rx *rx = static_cast<Rx *>(ctx);

		while (!Pio::sm_rx_empty(rx->m_pio, rx->m_sm))
			rx->word(Pio::sm_get(rx->m_pio, rx->m_sm));
	}

	/* Set the state machine up on pair's pin, waiting for the line to idle. start()
	 * prepares the configurations, since it may use flash.
	 */
	void TDL_RAM_FUNC(Rx::configure)(unsigned int pair)
	{
		Pio::sm_init(m_pio, m_sm, m_offset + lt_rx_offset_idle, &m_config[pair]);
		/* Y = 1: the start marker */
		Pio::sm_exec(m_pio, m_sm, Pio::encode_set(Pio::SET_Y, 1));
		m_pair = pair;
		m_active = false;
	}

	/* Block 1: ADB has block 0. The interrupt is the core's that creates it. */
	void Rx::start(Engine *engine, unsigned int rxa_pin, unsigned int rxb_pin,
		       unsigned int pair)
	{
		m_engine = engine;
		m_pins[Pair_A] = rxa_pin;
		m_pins[Pair_B] = rxb_pin;
		m_pio = Pio::block(1);
		m_offset = Pio::add_program(m_pio, &s_program);
		m_sm = Pio::claim_sm(m_pio, true);
		for (unsigned int i = 0; i < PAIRS; i++) {
			Pio::Config *c = &m_config[i];

			*c = Pio::default_config(&s_program, m_offset);
			Pio::config_in_pins(c, m_pins[i]);
			Pio::config_jmp_pin(c, m_pins[i]);
			Pio::config_clkdiv(c, (float)Pio::sys_clk_hz() / (BIT_RATE * RX_CYCLES));
			/* Levels to the right, 8 a word */
			Pio::config_in_shift(c, true, true, 8);
			Pio::config_fifo_join(c, Pio::JOIN_RX);
			Pio::gpio_init(m_pio, m_pins[i]);
			/* The receivers drive the pins: no pull (and none needed, E9) */
			GPIOPin(m_pins[i]).set_pull(gpio_pull_none);
			Pio::sm_set_pindirs(m_pio, m_sm, m_pins[i], 1, false);
		}
		configure(pair);
		Pio::set_irq_source(m_pio, 0, Pio::src_rx_not_empty(m_sm), true);
		m_irq = new InterruptPio(m_pio, 0);
		m_irq->set_callback(pio_irq, this, 0);
		m_irq->enable();
		Pio::sm_set_enabled(m_pio, m_sm, true);
	}

	void TDL_RAM_FUNC(Rx::set_pair)(unsigned int pair)
	{
		Pio::sm_set_enabled(m_pio, m_sm, false);
		Pio::sm_clear_fifos(m_pio, m_sm);
		configure(pair);
		Pio::sm_set_enabled(m_pio, m_sm, true);
	}

} /* namespace Lt */
