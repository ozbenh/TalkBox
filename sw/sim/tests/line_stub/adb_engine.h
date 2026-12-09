/*
 * A stand-in for the ADB engine (src/adb/adb_engine.h), for test_adb_line only. The test
 * includes it first, then the driver's source: the stand-in has the real header's include
 * guard, so the driver's own include of it adds nothing, and the driver calls the stand-in.
 * The test's rig is a
 * subclass: it takes the driver's handler calls (virtual here, unlike the engine's), and uses
 * the line API, which the driver lets only its engine use, through the methods below.
 */
#ifndef __ADB_ENGINE_H
#define __ADB_ENGINE_H

#include <cstdint>

#include "adb_line_pio.h"

namespace Adb {

	class Engine {
		friend class LineDriverPio;

	public:
		/* attach() makes this the driver's engine */
		void		attach(LineDriverPio *line)	{ m_line = line; line->m_engine = this; }

		void		start()				{ m_line->start(); }
		void		tx_send(const uint8_t *data, unsigned int len, unsigned int tlt_us)
			{ m_line->tx_send(data, len, tlt_us); }
		void		tx_cancel()			{ m_line->tx_cancel(); }
		void		srq_start()			{ m_line->srq_start(); }
		void		srq_stop()			{ m_line->srq_stop(); }
		unsigned int	rx_backlog() const		{ return m_line->rx_backlog(); }
		uint32_t	now_us() const			{ return m_line->now_us(); }
		bool		alarm_at(uint32_t at)		{ return m_line->alarm_at(at); }
		void		alarm_cancel()			{ m_line->alarm_cancel(); }
		void		set_high_limit_short()		{ m_line->set_high_limit_short(); }
		void		set_low_limit_short()		{ m_line->set_low_limit_short(); }
		void		set_low_limit_long()		{ m_line->set_low_limit_long(); }

	protected:
		Engine() : m_line(nullptr) { }
		virtual ~Engine() { }

		virtual void	rx_word(uint32_t word) = 0;
		virtual void	tx_result(uint32_t result) = 0;
		virtual void	alarm() = 0;

	private:
		LineDriverPio *	m_line;
	};

};

#endif /* __ADB_ENGINE_H */
