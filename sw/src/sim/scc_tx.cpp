/*
 * The Mac's LocalTalk transmitter, in the simulator (scc_tx.h)
 */
#include "scc_tx.h"

const SccTx::Config SccTx::DEFAULT = {
	230400.0,		/* rate */
	0.0,			/* offset */
	0,			/* jitter */
	0,			/* ones_before */
	2,			/* flags: the Mac Plus sends two, just short of a third */
	15,			/* ones_after: about 14 to 16 */
	true,			/* sync */
	Sim::us(7),		/* sync_on: about 1.6 bits */
	Sim::us(13),		/* sync_off: about 3 bits */
	Sim::us(30),		/* hold */
	1,			/* seed */
};

SccTx::SccTx(Sim::Scheduler *sim, LtPair *pair, const Config *config)
	: m_sim(sim), m_pair(pair), m_config(*config), m_rand(config->seed),
	  m_timer(sim, this), m_next(0), m_end(0)
{
}

uint16_t SccTx::fcs(const uint8_t *packet, unsigned int len)
{
	uint16_t crc = 0xffff;

	for (unsigned int i = 0; i < len; i++) {
		crc ^= packet[i];
		for (int k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (crc & 1 ? 0x8408 : 0);
	}
	return ~crc;
}

void SccTx::step(Sim::time_ps_t at, bool on, bool level)
{
	/* Jitter never puts a change before the one before it */
	if (m_steps.size() > m_next && at < m_steps.back().at)
		at = m_steps.back().at;
	m_steps.push_back({ at, on, level });
	if (!m_timer.running())
		m_timer.start(m_steps[m_next].at);
}

Sim::time_ps_t SccTx::jittered(double at)
{
	if (!m_config.jitter)
		return (Sim::time_ps_t)at;
	std::uniform_int_distribution<int64_t> d(-(int64_t)m_config.jitter, m_config.jitter);
	return (Sim::time_ps_t)(at + d(m_rand));
}

void SccTx::expired(Sim::Timer *t)
{
	const Step *s = &m_steps[m_next++];

	m_pair->drive(s->on, s->level);
	if (m_next < m_steps.size()) {
		m_timer.start(m_steps[m_next].at);
	} else {
		m_steps.clear();
		m_next = 0;
	}
}

/* The cells of bits (0 or 1 each), from t */
void SccTx::frame(Sim::time_ps_t t, const std::vector<uint8_t> &bits)
{
	double cell = 1e12 / (m_config.rate * (1 + m_config.offset));
	bool level = true;

	if (t < m_end)
		t = m_end;
	if (m_config.sync) {
		step(t, true, false);
		step(t + m_config.sync_on, false, true);
		t += m_config.sync_on + m_config.sync_off;
	}
	/* On at the idle level: no change until the first boundary */
	step(t, true, true);
	double at = t;
	for (uint8_t b : bits) {
		level = !level;
		step(jittered(at), true, level);
		if (!b) {
			level = !level;
			step(jittered(at + cell / 2), true, level);
		}
		at += cell;
	}
	Sim::time_ps_t end = (Sim::time_ps_t)at + m_config.hold;
	step(end, false, true);
	m_end = end;
}

void SccTx::send(Sim::time_ps_t t, const uint8_t *packet, unsigned int len)
{
	std::vector<uint8_t> bits;
	uint16_t f = fcs(packet, len);
	unsigned int run = 0;

	auto raw_byte = [&bits](uint8_t v) {
		for (int i = 0; i < 8; i++)
			bits.push_back((v >> i) & 1);
	};
	auto stuffed_byte = [&bits, &run](uint8_t v) {
		for (int i = 0; i < 8; i++) {
			unsigned int b = (v >> i) & 1;
			bits.push_back(b);
			run = b ? run + 1 : 0;
			if (run == 5) {
				bits.push_back(0);
				run = 0;
			}
		}
	};

	for (unsigned int i = 0; i < m_config.ones_before; i++)
		bits.push_back(1);
	for (unsigned int i = 0; i < m_config.flags; i++)
		raw_byte(0x7e);
	for (unsigned int i = 0; i < len; i++)
		stuffed_byte(packet[i]);
	stuffed_byte(f & 0xff);
	stuffed_byte(f >> 8);
	raw_byte(0x7e);
	for (unsigned int i = 0; i < m_config.ones_after; i++)
		bits.push_back(1);
	frame(t, bits);
}

void SccTx::send_bits(Sim::time_ps_t t, const uint8_t *data, unsigned int nbits)
{
	std::vector<uint8_t> bits;

	for (unsigned int i = 0; i < nbits; i++)
		bits.push_back((data[i / 8] >> (i % 8)) & 1);
	frame(t, bits);
}
