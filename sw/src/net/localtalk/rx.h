#ifndef __LT_RX_H
#define __LT_RX_H

/*
 * LocalTalk receive: Rx runs rx.pio on one state machine, on one pair of the serial port
 * at a time: the pair the Mac sends on, once the Engine knows it, or each in turn while
 * the Engine looks for it.
 *
 * The interrupt runs when the state machine's RX FIFO holds words. It turns each data
 * word into 8 line bits and gives them to the Deframer, which takes the framing off. At a
 * burst's end (activity on the pair, then a missing clock), it calls the Engine with what
 * the Deframer found: the Engine answers from there, within the inter-frame gap. The PIO
 * puts the starts and ends in its FIFO with the bytes, so they arrive in order however
 * late the interrupt runs.
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_pio_rp2040.h"

#include "frame.h"

namespace Lt {

	class Engine;

	class Rx {
	public:
		enum Pair {
			Pair_A,
			Pair_B,
		};
		static const unsigned int PAIRS = 2;

		Rx();

		/* Start receiving on pair, with the pins of pair A's and pair B's receivers.
		 * At each burst's end the interrupt, the calling core's, calls engine.
		 */
		void		start(Engine *engine, unsigned int rxa_pin, unsigned int rxb_pin,
				      unsigned int pair);

		/* Listen to pair from now on: stop the state machine, move it to the pair's
		 * pin, and start it again, waiting for the line to idle. A burst under way
		 * gets no end. Call it on the receiver's core with interrupts masked, while
		 * the line is quiet.
		 */
		void		set_pair(unsigned int pair);
		inline unsigned int pair() const	{ return m_pair; }

		inline Deframer *deframer()		{ return &m_deframer; }

		/* Carrier sense, on the receiver's core: return true while a burst is under
		 * way, and the times in us of the last burst's start and end
		 */
		inline bool	active() const		{ return m_active; }
		inline uint64_t	last_start() const	{ return m_last_start; }
		inline uint64_t	last_end() const	{ return m_last_end; }

	private:
		static void	pio_irq(void *ctx, int id);
		void		configure(unsigned int pair);
		void		word(uint32_t w);

		Engine *		m_engine;
		Tdl::Pio::Block		m_pio;
		unsigned int		m_sm;
		unsigned int		m_offset;
		unsigned int		m_pins[PAIRS];
		Tdl::Pio::Config	m_config[PAIRS];
		unsigned int		m_pair;
		Tdl::InterruptPio *	m_irq;
		uint8_t			m_level;	/* at 3/4 of the last cell */
		volatile bool		m_active;
		volatile uint64_t	m_last_start;
		volatile uint64_t	m_last_end;
		Deframer		m_deframer;
	};

} /* namespace Lt */

#endif /* __LT_RX_H */
