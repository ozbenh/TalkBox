#ifndef __LT_PAIR_H
#define __LT_PAIR_H

/*
 * A LocalTalk pair in the simulator, as the TalkBox's receiver sees it.
 *
 * One driver at a time (the Mac's, on the pair it sends on): while it
 * drives, the receiver outputs its level; when nothing drives the pair,
 * the receiver's fail-safe level, high. The receiver's output drives a
 * pin of the chip. Its delay is not modelled.
 */

#include "tdl_sim_board.h"

#include "sim.h"

class LtPair {
public:
	/* Hears each change of the pair's level: the Mac's receiver (scc_rx.h) */
	class Listener {
	public:
		virtual void	pair_changed(bool level) = 0;
	protected:
		~Listener() { }
	};

	/* The receiver's output, to pin */
	LtPair(unsigned int pin);

	inline void	set_listener(Listener *l)	{ m_listener = l; }

	/* The driver: on, and the level it drives */
	void		drive(bool on, bool level);
	inline bool	level() const	{ return m_on ? m_level : true; }

private:
	bool		m_on;
	bool		m_level;
	Sim::Pin	m_out;
	Listener *	m_listener;
};

#endif /* __LT_PAIR_H */
