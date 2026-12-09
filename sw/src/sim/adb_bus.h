#ifndef __ADB_BUS_H
#define __ADB_BUS_H

/*
 * The ADB line in the simulator, a wired AND: it is low while any port
 * pulls it low, high otherwise.
 *
 * Each participant (the Mac's controller, a keyboard, the TalkBox's PIO
 * pin) has a Port. Every change of the line is told to every port, the
 * one that caused it too, in the order the ports were made, at the
 * simulated time it happens. A port may pull or release from edge();
 * a change it causes is told to all the ports once the current one has
 * been, and a change undone at once is not told at all.
 *
 * Rise time: when the last port releases, the line goes high only after
 * the bus's rise time (0 by default: at once), and not at all if a port
 * pulls it again before then. This is the time the line takes to cross
 * the readers' threshold.
 *
 * The bus can write a VCD trace: the line, and for each port when it
 * pulls (1) or not (0). PulseView and GTKWave read it.
 */

#include <cstdio>

#include "tdl_common.h"
#include "tdl_list.h"

#include "sim.h"

class AdbBus : private Sim::Timer::Client {
public:
	class Port : private Tdl::ListNode<Port> {
		friend class Tdl::List<Port>;
		friend class AdbBus;

	public:
		/* name: for the trace, no spaces, kept as given */
		Port(AdbBus *bus, const char *name);

		/* Pull the line low, or let go of it */
		void		pull(bool low);

		inline bool	pulling() const	{ return m_low; }
		inline AdbBus *	bus() const	{ return m_bus; }

		/* The line changed to level, at time t */
		virtual void	edge(Sim::time_ps_t t, bool level) { }

	protected:
		/* Lets go of the line first */
		virtual ~Port();

	private:
		AdbBus *	m_bus;
		const char *	m_name;
		bool		m_low;
		/* Its signal in the trace */
		char		m_vcd_id;
	};

	AdbBus(Sim::Scheduler *sim, Sim::time_ps_t rise_time = 0);
	/* After all its ports */
	~AdbBus();

	inline bool	level() const	{ return m_level; }
	inline Sim::Scheduler *	sim() const	{ return m_sim; }

	/* Write a VCD trace to path from now on. Make all the ports first.
	 * False if the file can't be written.
	 */
	bool		trace(const char *path);

private:
	virtual void	expired(Sim::Timer *timer);

	/* After a port pulled or let go */
	void		update();
	void		set_level(bool level);

	void		vcd_time();
	void		vcd_value(char id, bool value);

	Sim::Scheduler *	m_sim;
	Sim::time_ps_t	m_rise_time;
	Sim::Timer	m_rise;
	Tdl::List<Port>	m_ports;
	/* How many ports pull */
	unsigned int	m_pulling;
	bool		m_level;
	/* Telling the ports about a change */
	bool		m_telling;

	FILE *		m_vcd;
	Sim::time_ps_t	m_vcd_last;
};

#endif /* __ADB_BUS_H */
