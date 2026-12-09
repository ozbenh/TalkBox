#ifndef __LT_FRAME_H
#define __LT_FRAME_H

/*
 * LocalTalk frames: the Deframer takes the SDLC framing off what Rx receives, in the
 * receive interrupt (tx.h's Encoder puts it on).
 *
 * The framing: a flag is six 1s between 0s; after five 1s, a 0 is a stuffed bit, which
 * the receiver drops; seven 1s are an abort. A frame is what lies between two flags: whole
 * bytes, the last two the FCS (CRC-16/X-25: over the whole frame, without the final
 * inversion, a good one leaves 0xf0b8). Flags may share their 0 or not, and need not be
 * on a byte boundary. docs/localtalk.md has examples.
 */

#include <cstdint>

#include "tdl_common.h"

namespace Lt {

	/* The FCS's CRC, four bits at a time, for the Deframer and the Encoder */
	extern const uint16_t FCS_NIBBLE[16];

	/* Return crc with b added */
	static inline uint16_t fcs_byte(uint16_t crc, uint8_t b)
	{
		crc ^= b;
		crc = (crc >> 4) ^ FCS_NIBBLE[crc & 0xf];
		return (crc >> 4) ^ FCS_NIBBLE[crc & 0xf];
	}

	/*
	 * Takes the SDLC framing off what one pair receives, in the receive interrupt, a burst
	 * at a time. Rx calls start() when activity starts, bits() with each byte of line bits,
	 * and end() at the missing clock. The Deframer drops the stuffed bits, finds the flags
	 * and the aborts, writes each frame's bytes into the buffer that set_buffer() gave it,
	 * and checks the FCS as the bytes arrive. Without a buffer (the Engine's detect mode),
	 * it still checks every frame and counts the good ones.
	 */
	class Deframer {
	public:
		struct Result {
			uint8_t		hdr[3];		/* the last frame's dst, src and type */
			uint16_t	len;		/* the last frame's length, FCS included */
			/* The last frame: whole bytes, its FCS good, the buffer big enough */
			bool		good;
			bool		aborted;	/* seven 1s cut a frame */
			unsigned int	frames;		/* the good frames in the burst */
		};

		Deframer();

		/* Write the frames to buf, at most max bytes each, from the next burst on;
		 * with buf nullptr, only check them. A burst with two frames leaves the second
		 * one in buf.
		 */
		void		set_buffer(uint8_t *buf, unsigned int max);

		/* Return the buffer that the burst under way, or the last one, writes to */
		inline uint8_t *buffer() const		{ return m_buf; }

		/* Start a burst */
		void		start();

		/* Take 8 line bits, the first to arrive in bit 0 */
		void		bits(uint8_t raw);

		/* End the burst, and return what it held. A frame without its closing flag
		 * doesn't count.
		 */
		inline const Result *end() const	{ return &m_result; }

	private:
		void		flag();
		void		byte(uint8_t b);
		inline bool	under_way() const	{ return m_len || m_nbits > 6; }

		uint8_t *	m_next_buf;	/* from the next start() on */
		uint16_t	m_next_max;
		uint8_t *	m_buf;
		uint16_t	m_max;
		bool		m_in_frame;	/* after a flag */
		bool		m_cut;		/* the frame was longer than m_max */
		uint8_t		m_run;		/* 1s in a row */
		uint8_t		m_nbits;	/* in m_acc */
		/* The bits not yet in a byte, the oldest in bit 0 */
		uint16_t	m_acc;
		uint16_t	m_len;		/* the frame's bytes so far */
		uint16_t	m_crc;
		uint8_t		m_hdr[3];
		Result		m_result;
	};

} /* namespace Lt */

#endif /* __LT_FRAME_H */
