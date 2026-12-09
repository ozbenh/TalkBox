/*
 * The Mac's LocalTalk receiver, in the simulator (scc_rx.h)
 */
#include <algorithm>

#include "scc_rx.h"

SccRx::SccRx(Sim::Scheduler *sim, LtPair *pair, Client *client)
	: m_sim(sim), m_client(client), m_quiet(sim, this), m_cell(1e12 / 230400.0),
	  m_active(false), m_mid(false), m_boundary(0), m_start(0), m_last(0), m_byte(0),
	  m_nbits(0), m_deframer()
{
	m_deframer.set_buffer(m_buf, sizeof(m_buf));
	pair->set_listener(this);
}

void SccRx::bit(unsigned int b)
{
	m_byte |= b << m_nbits;
	if (++m_nbits == 8) {
		m_deframer.bits(m_byte);
		m_byte = 0;
		m_nbits = 0;
	}
}

void SccRx::pair_changed(bool level)
{
	Sim::time_ps_t now = m_sim->now();

	if (!m_active) {
		/* Activity starts with a fall from the idle level, as for rx.pio: the
		 * driver going off after a low cell only brings the line back up
		 */
		if (level)
			return;
		m_active = true;
		m_start = now;
		m_boundary = now;
		m_mid = false;
		m_byte = 0;
		m_nbits = 0;
		m_deframer.start();
	} else if (now - m_boundary < 0.75 * m_cell) {
		m_mid = true;
	} else {
		bit(!m_mid);
		m_boundary = now;
		m_mid = false;
	}
	m_last = now;
	m_quiet.start(now + (Sim::time_ps_t)(1.5 * m_cell));
}

void SccRx::expired(Sim::Timer *t)
{
	Burst b;

	m_active = false;
	b.start = m_start;
	b.end = m_last;
	b.r = *m_deframer.end();
	b.data.assign(m_buf, m_buf + std::min<size_t>(b.r.len, sizeof(m_buf)));
	bursts.push_back(b);
	if (m_client)
		m_client->burst(&bursts.back());
}
