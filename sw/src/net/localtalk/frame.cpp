/*
 * LocalTalk frames (frame.h)
 */
#include <cstring>

#include "frame.h"

/* CRC-16/X-25, without the final inversion: a good frame leaves this */
#define FCS_GOOD		0xf0b8

using namespace Tdl;

namespace Lt {

	const uint16_t FCS_NIBBLE[16] = {
		0x0000, 0x1081, 0x2102, 0x3183, 0x4204, 0x5285, 0x6306, 0x7387,
		0x8408, 0x9489, 0xa50a, 0xb58b, 0xc60c, 0xd68d, 0xe70e, 0xf78f,
	};

	Deframer::Deframer()
		: m_next_buf(nullptr), m_next_max(0), m_buf(nullptr), m_max(0), m_in_frame(false),
		  m_cut(false), m_run(0), m_nbits(0),
		  m_acc(0), m_len(0), m_crc(0), m_hdr(), m_result()
	{
	}

	void TDL_RAM_FUNC(Deframer::set_buffer)(uint8_t *buf, unsigned int max)
	{
		m_next_buf = buf;
		m_next_max = buf ? max : 0;
	}

	void TDL_RAM_FUNC(Deframer::start)()
	{
		m_buf = m_next_buf;
		m_max = m_next_max;
		m_in_frame = false;
		m_run = 0;
		m_nbits = 0;
		m_acc = 0;
		m_len = 0;
		memset(&m_result, 0, sizeof(m_result));
	}

	void TDL_RAM_FUNC(Deframer::byte)(uint8_t b)
	{
		if (m_len < sizeof(m_hdr))
			m_hdr[m_len] = b;
		if (m_len < m_max)
			m_buf[m_len] = b;
		else if (m_buf)
			m_cut = true;
		m_crc = fcs_byte(m_crc, b);
		if (m_len < 0xffff)
			m_len++;
	}

	/* End the frame under way, if any, and start the next one. The six bits that the
	 * Deframer holds back are the flag's own 0 and five 1s.
	 */
	void TDL_RAM_FUNC(Deframer::flag)()
	{
		if (m_in_frame && under_way()) {
			m_result.len = m_len;
			m_result.good = m_nbits == 6 && !m_cut && m_len >= 2 && m_crc == FCS_GOOD;
			memcpy(m_result.hdr, m_hdr, sizeof(m_hdr));
			if (m_result.good)
				m_result.frames++;
		}
		m_in_frame = true;
		m_cut = false;
		m_nbits = 0;
		m_acc = 0;
		m_len = 0;
		m_crc = 0xffff;
		memset(m_hdr, 0, sizeof(m_hdr));
	}

	/* Hold back the last six bits of the frame: if a flag follows, they are its 0 and
	 * five 1s. A byte goes out once 14 bits wait.
	 */
	void TDL_RAM_FUNC(Deframer::bits)(uint8_t raw)
	{
		for (unsigned int i = 0; i < 8; i++, raw >>= 1) {
			if (raw & 1) {
				m_run++;
				if (m_run == 7 && m_in_frame) {
					if (under_way())
						m_result.aborted = true;
					m_in_frame = false;
				}
				if (m_run > 5 || !m_in_frame)
					continue;
				m_acc |= 1u << m_nbits;
			} else {
				unsigned int run = m_run;

				m_run = 0;
				if (run == 6) {
					flag();
					continue;
				}
				/* After five 1s, the sender's extra 0 */
				if (run == 5 || !m_in_frame)
					continue;
			}
			if (++m_nbits == 14) {
				byte(m_acc & 0xff);
				m_acc >>= 8;
				m_nbits = 6;
			}
		}
	}

} /* namespace Lt */
