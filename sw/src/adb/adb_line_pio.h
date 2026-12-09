#ifndef __ADB_LINE_PIO_H
#define __ADB_LINE_PIO_H

/*
 * The ADB line driver on the Pico.
 *
 * It uses the three PIO programs in adb.pio, their interrupt and one HW alarm.
 *
 * docs/adb_protocol.md describes how it works with the engine. It uses the PIO through
 * the TDL abstraction so the same code runs on the Pico and in the simulator.
 *
 * The application is responsible for creating the driver, then the engine (adb_engine.h)
 * with a pointer to it.
 *
 * The engine uses the protected line API below as a "friend" class.
 *
 * The receiver reports to the engine each level of the line as a word, the transmitter
 * reports the result of each reply, both from one interrupt, in that order; the alarm comes
 * from its own interrupt in case of timeouts and for ending SRQs. All three call the engine's
 * handlers directly from those interrupts.
 *
 * NOTE: Currently only one instance of the driver can exist, as we keep a static pointer
 * to it for the sake of the interrupt handlers. This limitation could be lifted if
 * that ever proved necessary. Also the driver and engine "know" each other and have
 * no virtual methods to avoid the overhead of vtable indirect calls. If we ever need
 * a driver selection at runtime we can change that (very unlikely). Another driver
 * would also probably require us to improve the abstraction a bit, rather than just
 * using the helpers here directly from the engine code. The split between engine and
 * driver is rather ... simplistic at the moment.
 *
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_pio_rp2040.h"
#include "tdl_timer.h"

namespace Adb {

	class Engine;

	class LineDriverPio {
		friend class Engine;

	public:
		/* The receiver's words. Each reports a level that ended (the line changed)
		 * or that hit its time limit (a "still" word). A level that stays at a
		 * low level gets reported again at every occurrence of the limit + 3us
		 * (the 3us are not counted in the result, instructions between two
		 * counts). For a high, you get one still high and the limit drops.
		 */
		static const uint32_t RX_STILL_HIGH = 0xffffffffu;
		static const uint32_t RX_STILL_LOW = 0x7fffffffu;

		/* The receiver limits work as follows:
		 *
		 * - For lows, SHORT_LIMIT (511 us) applies, except during a reset. When the
		 *   engine detects a reset (the 4th "still low", about 2 ms), it switches the
		 *   receiver to LONG_LIMIT (65535 us) to avoid useless interrupts, and back to
		 *   SHORT_LIMIT when the line rises.
		 * - For highs, there is no limit while the bus is idle. At each attention, the
		 *   engine sets the high limit to SHORT_LIMIT. The receiver removes it when a
		 *   high outlasts it, which means the bus is idle again.
		 */
		static const uint32_t SHORT_LIMIT = 511;
		static const uint32_t LONG_LIMIT = 65535;

		/* Microseconds the receiver doesn't count, for a low and for a high. Measured
		 * in the simulator, 2.6 to 4.4 us for a low and 2.0 to 3.9 us for a high, as the
		 * line is sampled once a microsecond at both ends: a level reads within 1.5 us.
		 */
		static const unsigned int RX_LOW_OFFSET = 3;
		static const unsigned int RX_HIGH_OFFSET = 3;

		/* Returns the level the word counted, true for a high, false for low */
		static inline bool rx_level(uint32_t word)
			{ return word >> 31; }

		/* Check if it was a "still" word */
		static inline bool rx_still(uint32_t word)
			{ return word == RX_STILL_HIGH || word == RX_STILL_LOW; }

		/* Return the length in us of the level that ended or UINT32_MAX for a level
		 * counted from a limit other than SHORT_LIMIT (a high with no limit, a low
		 * during a reset).
		 */
		static inline uint32_t rx_us(uint32_t word)
		{
			uint32_t x = word & 0x7fffffffu;

			if (x > SHORT_LIMIT)
				return UINT32_MAX;
			return SHORT_LIMIT - x + (rx_level(word) ? RX_HIGH_OFFSET : RX_LOW_OFFSET);
		}

		/* The transmitter's result when the whole reply went out without a collision */
		static const uint32_t TX_DONE = 0xffffffffu;

		/* In case of collision, turns a result (other than TX_DONE) into the bit that
		 * collided: 0 during Tlt (nothing sent), else k for the high after the k-th bit
		 * sent, the start bit being the 1st. This is used for diagnostics and testing
		 * only.
		 */
		static inline unsigned int tx_collision_bit(uint32_t result, unsigned int len)
			{ return len * 8 + 1 - result; }


		/* The constructor don't do anything (other than initializing some member
		 * variables). The actual initialization happens in configure(). Similarly the
		 * destructor does nothing.
		 */
		LineDriverPio();
		~LineDriverPio();

		/* configure() records the pins, claims the state machines, loads the programs and
		 * sets up the pins. It sets tx_pin to 0 (line high) before making it an output, so
		 * that the transistor never pulls the line during set-up.
		 *
		 * Note about the pins polarity: The rx_pin reads the line value (1 = line high)
		 * while the tx_pin pulls it low when 1.
		 *
		 * This doesn't yet claim interrupts, so it can be called from any core before
		 * the engine starts.
		 */
		void		configure(unsigned int rx_pin, unsigned int tx_pin);

		/* Let go of the line and stops both state machines for good */
		void		stop();

#ifdef SIM
		/* Simulation only: stop the driver and destroys its timer and interrupt, while the
		 * simulated chip still exists. The simulator's tests call it before creating a
		 * new chip.
		 */
		void		deinit();
#endif

	protected:
		/* These are typically called by the engine */

		/* Install the interrupt handler and claims the alarm on the calling core,
		 * and enables the state machines. The engine calls it when it is ready, after
		 * configure().
		 */
		void		start();

		/* Arms tx to send a reply. The engine calls it when it decodes a Talk to
		 * one of our devices, before the command's stop bit. tx waits for the stop bit to
		 * end (an SRQ may hold it low longer), then watches the line stay high for tlt_us,
		 * the Tlt gap. It then sends a start bit, the len bytes of data (2 to 8) and a
		 * stop bit. If another device pulls the line low during Tlt or while tx sends, tx
		 * stops. Either way, the engine gets tx's result in tx_result(). tlt_us must be
		 * even, from 4 to 131074, as tx counts it in 2 us steps plus 4 us.
		 */
		void		tx_send(const uint8_t *data, unsigned int len, unsigned int tlt_us);

		/* Stop the transmitter, whatever it is doing, and gets it ready to send again:
		 * after a collision, or to give up a reply.
		 */
		void		tx_cancel();

		/* Start an SRQ: srq pulls the line low at the next fall, the stop bit's, and holds
		 * it. srq_stop() makes it let go, now.
		 */
		void		srq_start();
		void		srq_stop();

		/* Count the receiver words not yet handed to rx_word() */
		unsigned int	rx_backlog() const;

		/* The driver exposes its own "alarm" facility to the engine, this abstracts the
		 * engine from mucking around Tdl timers or SDK alarms directly. Additionally we
		 * play games with "now" being a 32-bit value, wraps are handled inside alarm_at().
		 *
		 * Note that alarm_at() sets the alarm for "at", and returns true if at has
		 * already passed (or is now), in which case the engine's alarm() will *NOT*
		 * be called (the engine then alarm()'s itself).
		 */
		uint32_t	now_us() const;
		bool		alarm_at(uint32_t at);
		void		alarm_cancel();

		/* Set The receiver's limits. The engine limits highs at each attention
		 * (rx removes the limit itself once a high outlasts it). It sets lows to long
		 * during a reset, and to short again at its end.
		 */
		void		set_high_limit_short();
		void		set_low_limit_short();
		void		set_low_limit_long();

	private:
		static void	pio_irq(void *ctx, int id);
		static void	timer_irq(void *ctx, int id);

		void		init_rx(unsigned int rx_pin);
		void		init_tx(unsigned int rx_pin, unsigned int tx_pin);
		void		init_srq(unsigned int rx_pin, unsigned int tx_pin);
		void		set_low_limit(unsigned int shift);

		Engine *	m_engine;

		static const unsigned int TX_GO_FLAG = 0;

		static LineDriverPio *s_driver;

		Tdl::Pio::Block	m_pio;
		unsigned int	m_rx_sm;
		unsigned int	m_tx_sm;
		unsigned int	m_tx_offset;
		unsigned int	m_srq_sm;
		unsigned int	m_srq_offset;
		bool		m_configured;

		/* Populated by start(), on the core that will take the interrupts */
		Tdl::OneShotTimer *m_timer;
		Tdl::InterruptPio *m_irq;
	};

};

#endif /* __ADB_LINE_PIO_H */
