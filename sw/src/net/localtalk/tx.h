#ifndef __LT_TX_H
#define __LT_TX_H

/*
 * LocalTalk send: Tx shifts out samples on one pair, half a bit cell each (tx.pio). It
 * sends a packet from its bytes: its Encoder makes the frame's samples (the lead, the
 * flags, the stuffed packet and its FCS, the closing flag and the 1s after it) as the
 * send interrupt fills the FIFO, so no waveform waits in memory. Tx knows no rules of when
 * to send: the Engine does.
 *
 * Tx runs on whichever core starts it, which takes its interrupt: call send() and busy()
 * on that core, with interrupts masked or from one of its interrupts. send() encodes only
 * the first word and starts the state machine, so it can answer from the receive interrupt
 * within the inter-frame gap; the send interrupt encodes the rest.
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_pio_rp2040.h"

namespace Lt {

	/* How a frame starts */
	enum Lead {
		Lead_Sync,	/* a dialog's first frame (RTS, ENQ): the sync pulse first */
		Lead_Answer,	/* an answer (CTS, ACK, the data after a CTS): the driver off a
				 * moment first */
	};

	/* Makes a frame's samples, a word at a time, from the packet's bytes */
	class Encoder {
	public:
		/* The flags before a frame. An answer must reach its destination byte within
		 * the IFG, and each flag takes 35 us: answers send Inside AppleTalk's least, two.
		 * If the Mac's SCC misses our answers, try three here; test_lt_engine then shows
		 * whether the answer still comes in time.
		 */
		static const unsigned int SYNC_FLAGS = 3;
		static const unsigned int ANSWER_FLAGS = 2;

		/* Start a frame for packet on pair. packet must stay until the frame is over. */
		void		start(unsigned int pair, const uint8_t *packet, unsigned int len,
				      Lead lead);

		/* Write the next word to *w and return true, or return false at the end */
		bool		word(uint32_t *w);

		/* Return how many samples the frame had, once word() returned false */
		inline unsigned int samples() const	{ return m_samples; }

	private:
		enum Part {
			Part_Lead,	/* the sync pulse or the delay, samples */
			Part_Idle,	/* a cell at the idle level, two samples */
			Part_Ones,	/* the 1s before the flags */
			Part_Flags,
			Part_Packet,	/* the packet, then its FCS, stuffed */
			Part_Close,	/* the closing flag */
			Part_Trail,	/* the 1s after it */
			Part_End,
		};

		uint32_t	sample();
		int		bit();
		void		next(Part part, unsigned int count);

		uint32_t	m_on;		/* the pair's enable */
		uint32_t	m_level;	/* the data, Tx::DATA or 0 */
		const uint8_t *	m_packet;
		uint16_t	m_len;
		uint16_t	m_index;	/* the byte, the FCS's two after the packet */
		uint8_t		m_bit;		/* in it */
		uint8_t		m_byte;
		uint8_t		m_run;		/* 1s in a row, for stuffing */
		bool		m_stuff;	/* a 0 to stuff next */
		uint16_t	m_crc;
		Part		m_part;
		unsigned int	m_count;	/* left in the part */
		unsigned int	m_lead_on;	/* of the lead, samples with the driver on */
		unsigned int	m_flags;
		bool		m_second;	/* the bit's second sample is next */
		uint32_t	m_next;
		unsigned int	m_samples;
	};

	class Tx {
	public:
		static const unsigned int WORD_SAMPLES = 10;
		/* A sample: the data, and the enable of the pair to drive */
		static const uint32_t	DATA = 1;
		static inline constexpr uint32_t enable(unsigned int pair) { return 2u << pair; }

		Tx();

		/* Start the sender, after the receivers (they share the PIO block), with the
		 * first of its three pins: the data, then pair A's and pair B's enables. The
		 * interrupt is the calling core's.
		 */
		void		start(unsigned int txd_pin);
		inline bool	started() const		{ return m_started; }

		/* Give the data's pad and that pair's enable to the PIO. Until then, and for
		 * the other pair, nothing it does reaches a driver.
		 */
		void		give_pads(unsigned int pair);

		/* Give the pads back to the CPU, as inputs, so that nothing the state
		 * machine does reaches a driver. Call it while Tx is idle.
		 */
		void		take_pads(unsigned int pair);

		/* Start sending packet on pair now. packet must stay until busy() returns
		 * false.
		 */
		void		send(unsigned int pair, const uint8_t *packet, unsigned int len,
				     Lead lead);

		/* Return true from send() until the driver is off */
		bool		busy() const;

		/* Return when the driver goes off: the time is right once the last word is
		 * in the FIFO
		 */
		inline uint64_t	off_at() const		{ return m_t0 + m_on_us; }

		/* Return how many frames the sender cut short because the interrupt came too
		 * late
		 */
		inline unsigned int starved() const	{ return m_starved; }

	private:
		static void	irq(void *ctx, int id);
		void		feed();
		void		finish(uint32_t on_us);

		Tdl::Pio::Block		m_pio;
		unsigned int		m_sm;
		unsigned int		m_txd_pin;
		bool			m_started;
		Tdl::InterruptPio *	m_irq;
		Encoder			m_enc;
		bool			m_done;		/* the last word is in the FIFO */
		unsigned int		m_words;	/* in the FIFO since send() */
		uint64_t		m_t0;
		uint32_t		m_on_us;
		unsigned int		m_starved;
	};

} /* namespace Lt */

#endif /* __LT_TX_H */
