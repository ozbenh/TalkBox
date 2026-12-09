/*
 * What the ADB tests on the simulated chip share (test_adb_line, test_adb_engine): the chip,
 * the pins, another device pulling the line, a recorder of its edges, and the lows it saw.
 */
#ifndef __ADB_TEST_LINE_H
#define __ADB_TEST_LINE_H

#include <vector>

#include "sim.h"
#include "tdl_rp2040_sim.h"
#include "adb_bus.h"

#include "adb_line_pio.h"

typedef Tdl::Sim::Rp2040 SimChip;

#define ADB_RX_PIN	5
#define ADB_TX_PIN	6

static const SimChip::Model MODELS[] = { SimChip::RP2040, SimChip::RP2350 };

static double us(Sim::time_ps_t t)
{
	return t / 1e6;
}

/* Another device on the line, pulling it as told */
struct Driver : public AdbBus::Port, public Sim::Timer::Client {
	Driver(AdbBus *bus) : AdbBus::Port(bus, "host"), m_timer(bus->sim(), this), m_next(0) { }
	~Driver() { }

	/* Pull low from at, for len */
	void low(Sim::time_ps_t at, Sim::time_ps_t len)
	{
		m_steps.push_back({ at, true });
		m_steps.push_back({ at + len, false });
		if (!m_timer.running())
			m_timer.start(m_steps[m_next].at);
	}

	virtual void expired(Sim::Timer *t)
	{
		pull(m_steps[m_next++].low);
		if (m_next < m_steps.size())
			m_timer.start(m_steps[m_next].at);
	}

	struct Step {
		Sim::time_ps_t	at;
		bool		low;
	};
	std::vector<Step> m_steps;
	Sim::Timer	m_timer;
	size_t		m_next;
};

/* Every change of the line */
struct Recorder : public AdbBus::Port {
	Recorder(AdbBus *bus) : AdbBus::Port(bus, "rec") { }
	~Recorder() { }

	virtual void edge(Sim::time_ps_t t, bool level) { m_edges.push_back({ t, level }); }

	struct Edge {
		Sim::time_ps_t	at;
		bool		level;
	};
	std::vector<Edge> m_edges;
};

typedef Adb::LineDriverPio Line;

/* The lows on the line after t */
struct Low {
	Sim::time_ps_t	at;
	Sim::time_ps_t	len;
};

template <typename R> static std::vector<Low> lows_after(R *r, Sim::time_ps_t t)
{
	std::vector<Low> v;
	const std::vector<Recorder::Edge> &e = r->rec.m_edges;
	for (size_t i = 0; i + 1 < e.size(); i++)
		if (e[i].at > t && !e[i].level)
			v.push_back({ e[i].at, e[i + 1].at - e[i].at });
	return v;
}

static const uint8_t EIGHT[] = { 0x5a, 0xc3, 0x01, 0x80, 0xff, 0x00, 0x96, 0x69 };

#define STOP_LEN	Sim::us(65)

#endif /* __ADB_TEST_LINE_H */
