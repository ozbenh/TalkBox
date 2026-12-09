#ifndef __LT_LOG_H
#define __LT_LOG_H

/*
 * LocalTalk in the log (tdl_log.h): Log puts each burst that the Engine logged there at the
 * debug level, with the burst's time, and the Engine's changes of state, pair and node ID
 * at the info level. It counts the lone edges (crosstalk, sync pulses: bursts with no frame)
 * instead of logging each, or the log couldn't keep up with them.
 */

#include <cstdint>
#include <cstdio>

#include "tdl_common.h"
#include "tdl_poll.h"

#include "engine.h"

namespace Lt {

	/* Write a burst as text into buf, of size bytes */
	void	format(const BurstLog *b, char *buf, unsigned int size);

	/* Print a burst as a line, "[lt]" and its time first */
	void	print(const BurstLog *b, FILE *f);

	/* Puts the Engine's bursts in the log, from the poll loop */
	class Log : public Tdl::Poller {
	public:
		/* The most bursts to log each poll */
		static const unsigned int PER_POLL = 8;
		/* Tell the lone edges with no frame to go with this often, at most */
		static const uint32_t	EDGES_US = 1000000;

		Log(Engine *engine);

		virtual void	poll();

	private:
		Engine *	m_engine;
		uint32_t	m_lost;
		int		m_state, m_pair, m_node;
		/* Lone edges since Log last told them, and when the first of them came */
		unsigned int	m_edges;
		uint64_t	m_edges_since;
	};

} /* namespace Lt */

#endif /* __LT_LOG_H */
