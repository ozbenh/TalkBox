#ifndef __SCC_RX_H
#define __SCC_RX_H

/*
 * The Mac's LocalTalk receiver, in the simulator: it hears a pair's
 * changes (lt_pair.h), turns FM0 into bits from the time between them,
 * and takes the framing off with TalkBox's own Deframer. A burst ends
 * 1.5 cells after the last change, as a missing clock; the receiver
 * then keeps what the Deframer found, and tells its client.
 *
 * A burst starts with a fall from the idle level, high, as rx.pio's do.
 * A change less than 3/4 of a cell after a cell's start is a 0's
 * mid-cell change; any later one starts the next cell. The last cell of
 * a burst has no change to close it, so the receiver drops it: it is
 * one of the 1s after the closing flag.
 */

#include <cstdint>
#include <vector>

#include "sim.h"
#include "lt_pair.h"
#include "net/localtalk/frame.h"

class SccRx : private LtPair::Listener, private Sim::Timer::Client {
public:
	struct Burst {
		Sim::time_ps_t		start;		/* its first change */
		Sim::time_ps_t		end;		/* its last change */
		Lt::Deframer::Result	r;
		std::vector<uint8_t>	data;		/* the last frame, FCS included */
	};

	class Client {
	public:
		virtual void	burst(const Burst *b) = 0;
	protected:
		~Client() { }
	};

	SccRx(Sim::Scheduler *sim, LtPair *pair, Client *client = nullptr);

	/* Every burst so far */
	std::vector<Burst>	bursts;

private:
	virtual void	pair_changed(bool level);
	virtual void	expired(Sim::Timer *t);
	void		bit(unsigned int b);

	Sim::Scheduler *	m_sim;
	Client *	m_client;
	Sim::Timer	m_quiet;
	double		m_cell;
	bool		m_active;
	bool		m_mid;
	Sim::time_ps_t	m_boundary;
	Sim::time_ps_t	m_start;
	Sim::time_ps_t	m_last;
	uint8_t		m_byte;
	unsigned int	m_nbits;
	Lt::Deframer	m_deframer;
	uint8_t		m_buf[1024];
};

#endif /* __SCC_RX_H */
