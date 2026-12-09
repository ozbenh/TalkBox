#ifndef __SCC_TX_H
#define __SCC_TX_H

/*
 * The Mac's LocalTalk transmitter, in the simulator: its serial chip
 * (a Z8530 SCC in SDLC mode with FM0 coding) and its driver, as seen on
 * the pair. For now its parameters are guesses and the Mac Plus's
 * figures; captures from a real Mac are to set them.
 *
 * A frame on the pair: the optional sync pulse (the driver on, the line
 * low, then off), then the driver on and FM0 cells: some 1s, the opening
 * flags, the packet and its FCS with stuffed bits, the closing flag, the
 * trailing 1s; then the driver left on, the line still, for a while,
 * and off. The driver comes on at the idle level (no change), and the
 * first cell boundary changes it.
 *
 * Bytes go LSB first. The FCS is CRC-16/X-25, sent low byte first.
 */

#include <cstdint>
#include <random>
#include <vector>

#include "sim.h"
#include "lt_pair.h"

class SccTx : private Sim::Timer::Client {
public:
	struct Config {
		double		rate;		/* bits a second */
		double		offset;		/* the rate's relative error */
		Sim::time_ps_t	jitter;		/* each change moved by up to this, either way */
		unsigned int	ones_before;	/* 1s before the first flag */
		unsigned int	flags;		/* opening flags */
		unsigned int	ones_after;	/* after the closing flag */
		bool		sync;		/* a sync pulse first */
		Sim::time_ps_t	sync_on, sync_off;
		Sim::time_ps_t	hold;		/* the driver on after the last cell */
		uint64_t	seed;		/* for the jitter */
	};
	/* 230.4 kbit/s exactly, no jitter: the Mac Plus's figures */
	static const Config DEFAULT;

	SccTx(Sim::Scheduler *sim, LtPair *pair, const Config *config = &DEFAULT);

	/* A frame for packet (destination, source, type, data), its FCS
	 * added, from t, or once the frames before it are sent
	 */
	void		send(Sim::time_ps_t t, const uint8_t *packet, unsigned int len);
	/* Bits as they are, FM0 coded, no flags or stuffing: for odd cases */
	void		send_bits(Sim::time_ps_t t, const uint8_t *bits, unsigned int nbits);

	/* When the last frame queued is over, the driver off */
	inline Sim::time_ps_t done() const	{ return m_end; }

	/* The FCS to send for a packet */
	static uint16_t	fcs(const uint8_t *packet, unsigned int len);

	inline const Config *config() const { return &m_config; }

private:
	struct Step {
		Sim::time_ps_t	at;
		bool		on;
		bool		level;
	};

	virtual void	expired(Sim::Timer *t);
	void		step(Sim::time_ps_t at, bool on, bool level);
	Sim::time_ps_t	jittered(double at);
	void		frame(Sim::time_ps_t t, const std::vector<uint8_t> &bits);

	Sim::Scheduler *	m_sim;
	LtPair *	m_pair;
	Config		m_config;
	std::mt19937_64	m_rand;
	Sim::Timer	m_timer;
	std::vector<Step> m_steps;
	size_t		m_next;
	Sim::time_ps_t	m_end;
};

#endif /* __SCC_TX_H */
