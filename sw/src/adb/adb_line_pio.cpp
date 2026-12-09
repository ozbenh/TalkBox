/*
 * The ADB line driver on the RP2350 (adb_line_pio.h)
 */
#include "tdl_common.h"
#include "tdl_gpio.h"
#include "tdl_pio_rp2040.h"
#include "tdl_timer.h"

#include "adb_line_pio.h"
#include "adb_engine.h"

/* Generated */
#include "adb.pio.h"

using namespace Tdl;

namespace Adb {

	LineDriverPio *LineDriverPio::s_driver;

	LineDriverPio::LineDriverPio()
		: m_engine(nullptr), m_pio(), m_rx_sm(0), m_tx_sm(0), m_tx_offset(0), m_srq_sm(0), m_srq_offset(0),
		  m_configured(false),
		  m_timer(nullptr), m_irq(nullptr)
	{
	}

	LineDriverPio::~LineDriverPio()
	{
	}


	/* Hand over rx's words to the engine before tx's result.
	 *
	 * tx pushes its result after the reply's last bit, so rx has pushed the
	 * words for the reply's lows by then, and the engine's self-check needs
	 * them when the result arrives.
	 */
	void TDL_RAM_FUNC(LineDriverPio::pio_irq)(void *ctx, int id)
	{
		LineDriverPio *d = s_driver;

		while (!Pio::sm_rx_empty(d->m_pio, d->m_rx_sm))
			d->m_engine->rx_word(Pio::sm_get(d->m_pio, d->m_rx_sm));
		while (!Pio::sm_rx_empty(d->m_pio, d->m_tx_sm))
			d->m_engine->tx_result(Pio::sm_get(d->m_pio, d->m_tx_sm));
	}

	void TDL_RAM_FUNC(LineDriverPio::timer_irq)(void *ctx, int id)
	{
		s_driver->m_engine->alarm();
	}

	void LineDriverPio::init_rx(unsigned int rx_pin)
	{
		static const Pio::Program rx = TDL_PIO_PROGRAM(adb_rx);
		unsigned int offset = Pio::add_program(m_pio, &rx);
		Pio::Config c = Pio::default_config(&rx, offset);

		Pio::config_in_pins(&c, rx_pin);
		Pio::config_jmp_pin(&c, rx_pin);

		/* Run the Rx state machine at 2 MHz, so that a counting
		 * turn of 2 cycles is 1 us */
		Pio::config_clkdiv(&c, (float)Pio::sys_clk_hz() / 2000000);

		/* Shift the ISR to the left, pushed by hand, and the OSR to the right, for
		 * the low limit
		 */
		Pio::config_in_shift(&c, false, false, 32);
		Pio::config_out_shift(&c, true, false, 32);
		Pio::config_fifo_join(&c, Pio::JOIN_RX);

		/* Give the Rx GPIO to the PIO and configure them */
		Pio::gpio_init(m_pio, rx_pin);
		/* Disable the pad's pull-down, which is on by default */
		GPIOPin(rx_pin).set_pull(gpio_pull_none);
		Pio::sm_set_pindirs(m_pio, m_rx_sm, rx_pin, 1, false);
		/* Start at "top", which counts the level the line is in */
		Pio::sm_init(m_pio, m_rx_sm, offset + adb_rx_offset_top, &c);

		/* Load the low limit into the OSR, all ones shifted right 23 */
		static_assert(SHORT_LIMIT == 0x1ff, "Unsupported SHORT_LIMIT");
		Pio::sm_exec(m_pio, m_rx_sm,
			     Pio::encode_mov_not(Pio::MOV_OSR, Pio::MOVS_NULL));
		Pio::sm_exec(m_pio, m_rx_sm, Pio::encode_out(Pio::OUT_NULL, 23));
		/* Give highs no limit until the first attention */
		Pio::sm_exec(m_pio, m_rx_sm,
			     Pio::encode_mov_not(Pio::MOV_Y, Pio::MOVS_NULL));
	}

	void LineDriverPio::init_tx(unsigned int rx_pin, unsigned int tx_pin)
	{
		static const Pio::Program tx = TDL_PIO_PROGRAM(adb_tx);
		m_tx_offset = Pio::add_program(m_pio, &tx);
		Pio::Config c = Pio::default_config(&tx, m_tx_offset);

		Pio::config_set_pins(&c, tx_pin, 1);
		Pio::config_in_pins(&c, rx_pin);
		Pio::config_jmp_pin(&c, rx_pin);
		/* Run Tx at 1 MHz, 1 us a cycle */
		Pio::config_clkdiv(&c, (float)Pio::sys_clk_hz() / 1000000);
		/* Send the bits MSB first, and pull the next word once 32 are out */
		Pio::config_out_shift(&c, false, true, 32);
		/* Push the result as soon as it is in the ISR */
		Pio::config_in_shift(&c, false, true, 32);

		Pio::sm_init(m_pio, m_tx_sm, m_tx_offset, &c);
		/* Release the line before the pin becomes an output */
		Pio::sm_exec(m_pio, m_tx_sm, Pio::encode_set(Pio::SET_PINS, 0));
		Pio::sm_set_pindirs(m_pio, m_tx_sm, tx_pin, 1, true);
		Pio::gpio_init(m_pio, tx_pin);
	}

	void LineDriverPio::init_srq(unsigned int rx_pin, unsigned int tx_pin)
	{
		static const Pio::Program srq = TDL_PIO_PROGRAM(adb_srq);
		m_srq_offset = Pio::add_program(m_pio, &srq);
		Pio::Config c = Pio::default_config(&srq, m_srq_offset);

		Pio::config_set_pins(&c, tx_pin, 1);
		Pio::config_in_pins(&c, rx_pin);
		/* Run at the system clock, to pull the line as soon as it falls */
		Pio::sm_init(m_pio, m_srq_sm, m_srq_offset, &c);
		/* Release the line: tx made the pin an output */
		Pio::sm_exec(m_pio, m_srq_sm, Pio::encode_set(Pio::SET_PINS, 0));
	}

	void LineDriverPio::configure(unsigned int rx_pin, unsigned int tx_pin)
	{
		TDL_ASSERT(!m_configured);
		/* Use block 0, as the others are LocalTalk's and USB's */
		m_pio = Pio::block(0);
		m_rx_sm = Pio::claim_sm(m_pio, true);
		m_tx_sm = Pio::claim_sm(m_pio, true);
		m_srq_sm = Pio::claim_sm(m_pio, true);
		/* Clear the flag that arms tx */
		Pio::irq_clear(m_pio, TX_GO_FLAG);
		init_rx(rx_pin);
		init_tx(rx_pin, tx_pin);
		init_srq(rx_pin, tx_pin);
		Pio::set_irq_source(m_pio, 0, Pio::src_rx_not_empty(m_rx_sm), true);
		Pio::set_irq_source(m_pio, 0, Pio::src_rx_not_empty(m_tx_sm), true);
		m_configured = true;
	}

	void LineDriverPio::start()
	{
		TDL_ASSERT(m_configured && m_engine);
		/* There is only one driver */
		TDL_ASSERT(!s_driver);
		s_driver = this;

		m_irq = new InterruptPio(m_pio, 0);
		m_irq->set_callback(pio_irq, nullptr, 0);
		m_irq->enable();

		m_timer = new OneShotTimer();
		m_timer->set_callback(timer_irq, nullptr, 0);

		Pio::sm_set_enabled(m_pio, m_tx_sm, true);
		Pio::sm_set_enabled(m_pio, m_rx_sm, true);
	}

	unsigned int TDL_RAM_FUNC(LineDriverPio::rx_backlog)() const
	{
		return Pio::sm_rx_level(m_pio, m_rx_sm);
	}

	void TDL_RAM_FUNC(LineDriverPio::tx_send)(const uint8_t *data, unsigned int len,
						  unsigned int tlt_us)
	{
		TDL_ASSERT(len >= 2 && len <= 8);
		TDL_ASSERT(tlt_us >= 4 && tlt_us <= 131074 && !(tlt_us & 1));

		/* Lay out the bits from the top of word 1 down: the start bit (1),
		 * the data, then the stop bit (0)
		 */
		unsigned int n = len * 8 + 2;
		uint32_t words[4] = { (uint32_t)(tlt_us - 4) / 2 << 16 | (n - 1), 0x80000000u, 0, 0 };
		for (unsigned int i = 0; i < len; i++) {
			unsigned int bit = 1 + 8 * i;
			uint32_t *w = &words[1 + bit / 32];
			unsigned int shift = bit % 32;

			/* A byte may straddle two words */
			*w |= (uint32_t)data[i] << 24 >> shift;
			if (shift > 24)
				w[1] |= (uint32_t)data[i] << (56 - shift);
		}
		/* The words fill the FIFO at most (4 for 8 bytes), and tx_cancel() empties
		 * it after any reply that didn't go out whole. A full FIFO here means a word
		 * of the last reply is still in it, and sm_put() would drop this one.
		 */
		for (unsigned int i = 0; i < 1 + (n + 31) / 32; i++) {
			TDL_ASSERT(!Pio::sm_tx_full(m_pio, m_tx_sm));
			Pio::sm_put(m_pio, m_tx_sm, words[i]);
		}
		/* Tell tx to go, now that its words are all in */
		Pio::irq_force(m_pio, TX_GO_FLAG);
	}

	void TDL_RAM_FUNC(LineDriverPio::tx_cancel)()
	{
		Pio::sm_set_enabled(m_pio, m_tx_sm, false);
		Pio::sm_clear_fifos(m_pio, m_tx_sm);
		Pio::sm_restart(m_pio, m_tx_sm);
		Pio::irq_clear(m_pio, TX_GO_FLAG);
		Pio::sm_exec(m_pio, m_tx_sm, Pio::encode_set(Pio::SET_PINS, 0));
		Pio::sm_exec(m_pio, m_tx_sm, Pio::encode_jmp(m_tx_offset));
		Pio::sm_set_enabled(m_pio, m_tx_sm, true);
	}

	void TDL_RAM_FUNC(LineDriverPio::srq_start)()
	{
		Pio::sm_set_enabled(m_pio, m_srq_sm, true);
	}

	/* Stop srq, release the line, and put srq back at its start for the next SRQ. The
	 * forced instructions run at once on the stopped state machine.
	 */
	void TDL_RAM_FUNC(LineDriverPio::srq_stop)()
	{
		Pio::sm_set_enabled(m_pio, m_srq_sm, false);
		Pio::sm_exec(m_pio, m_srq_sm, Pio::encode_set(Pio::SET_PINS, 0));
		Pio::sm_exec(m_pio, m_srq_sm, Pio::encode_jmp(m_srq_offset));
	}

	void TDL_RAM_FUNC(LineDriverPio::set_high_limit_short)()
	{
		Pio::sm_exec(m_pio, m_rx_sm,
			     Pio::encode_mov(Pio::MOV_Y, Pio::MOVS_OSR));
	}

	/* Load all ones into the OSR, shifted right by shift. Between the two forced
	 * instructions the OSR holds all ones, and rx would count a low it loaded then with no
	 * limit, so rx is stopped for them. rx loses a fraction of a microsecond of counting,
	 * in a level whose length the engine doesn't use (the reset's low, or the high after
	 * it).
	 */
	void TDL_RAM_FUNC(LineDriverPio::set_low_limit)(unsigned int shift)
	{
		Pio::sm_set_enabled(m_pio, m_rx_sm, false);
		Pio::sm_exec(m_pio, m_rx_sm,
			     Pio::encode_mov_not(Pio::MOV_OSR, Pio::MOVS_NULL));
		Pio::sm_exec(m_pio, m_rx_sm, Pio::encode_out(Pio::OUT_NULL, shift));
		Pio::sm_set_enabled(m_pio, m_rx_sm, true);
	}

	void TDL_RAM_FUNC(LineDriverPio::set_low_limit_short)()
	{
		set_low_limit(23);
	}

	void TDL_RAM_FUNC(LineDriverPio::set_low_limit_long)()
	{
		static_assert(LONG_LIMIT == 0xffff, "the long limit is loaded as 16 ones");
		set_low_limit(16);
	}

#ifdef SIM
	void LineDriverPio::deinit()
	{
		stop();
		if (m_irq)
			m_irq->disable();
		delete m_irq;
		delete m_timer;
		m_irq = nullptr;
		m_timer = nullptr;
		m_configured = false;
		if (s_driver == this)
			s_driver = nullptr;
	}
#endif

	void LineDriverPio::stop()
	{
		if (!m_configured)
			return;
		tx_cancel();
		srq_stop();
		Pio::sm_set_enabled(m_pio, m_tx_sm, false);
		Pio::sm_set_enabled(m_pio, m_rx_sm, false);
	}

	uint32_t TDL_RAM_FUNC(LineDriverPio::now_us)() const
	{
		return (uint32_t)timer_now_us();
	}

	/* Don't arm a time already past: the engine then runs it straight away */
	bool TDL_RAM_FUNC(LineDriverPio::alarm_at)(uint32_t at)
	{
		uint64_t now = timer_now_us();
		uint64_t t = now + (int32_t)(at - (uint32_t)now);

		if (t <= now)
			return true;
		m_timer->start(t);
		return false;
	}

	void TDL_RAM_FUNC(LineDriverPio::alarm_cancel)()
	{
		m_timer->cancel();
	}

};
