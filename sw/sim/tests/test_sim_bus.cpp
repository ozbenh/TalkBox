/*
 * Host tests of the simulator's time (TDL's tdl_sim_sched.h) and ADB line
 * (src/sim/adb_bus.h). Run from the build directory: the trace test
 * writes test_sim_bus.vcd there.
 */
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "sim.h"
#include "adb_bus.h"

#include "check.h"

/* Writes down which of its timers expired, and when */
struct TimerLog : public Sim::Timer::Client {
	struct Entry {
		Sim::Timer *	timer;
		Sim::time_ps_t	at;
	};

	TimerLog(Sim::Scheduler *sim) : m_sim(sim), m_then(nullptr), m_then_at(0) { }

	virtual void expired(Sim::Timer *timer)
	{
		m_log.push_back({ timer, m_sim->now() });
		/* Start another one from here, once */
		if (m_then) {
			Sim::Timer *t = m_then;
			m_then = nullptr;
			t->start(m_then_at);
		}
	}

	Sim::Scheduler *	m_sim;
	std::vector<Entry>	m_log;
	Sim::Timer *		m_then;
	Sim::time_ps_t		m_then_at;
};

static void test_timers()
{
	Sim::Scheduler sim(Sim::Scheduler::PACE_FAST);
	TimerLog log(&sim);
	Sim::Timer a(&sim, &log), b(&sim, &log), c(&sim, &log), d(&sim, &log);

	CHECK(!sim.pending());
	sim.poll();			/* nothing to run: no harm */
	CHECK(sim.now() == 0);

	/* Same time: in start order, in one poll() */
	a.start(Sim::us(10));
	b.start(Sim::us(5));
	c.start(Sim::us(5));
	CHECK(sim.pending());
	sim.poll();
	CHECK(sim.now() == Sim::us(5));
	CHECK(log.m_log.size() == 2);
	CHECK(log.m_log[0].timer == &b && log.m_log[1].timer == &c);
	CHECK(log.m_log[0].at == Sim::us(5));
	CHECK(!b.running() && a.running());

	sim.poll();
	CHECK(sim.now() == Sim::us(10));
	CHECK(log.m_log.size() == 3 && log.m_log[2].timer == &a);
	CHECK(!sim.pending());

	/* Moved and cancelled */
	log.m_log.clear();
	a.start_in(Sim::us(3));
	b.start_in(Sim::us(1));
	CHECK(a.when() == Sim::us(13));
	a.start(Sim::us(11));		/* moved earlier */
	b.cancel();
	CHECK(!b.running());
	sim.poll();
	CHECK(log.m_log.size() == 1 && log.m_log[0].timer == &a);
	CHECK(sim.now() == Sim::us(11));
	CHECK(!sim.pending());

	/* Started from expired() for the same time: still in that poll() */
	log.m_log.clear();
	a.start(Sim::us(20));
	log.m_then = &d;
	log.m_then_at = Sim::us(20);
	sim.poll();
	CHECK(log.m_log.size() == 2);
	CHECK(log.m_log[1].timer == &d && log.m_log[1].at == Sim::us(20));

	/* ... and for later: the next poll() */
	log.m_log.clear();
	a.start(Sim::us(30));
	log.m_then = &d;
	log.m_then_at = Sim::us(31);
	sim.poll();
	CHECK(log.m_log.size() == 1);
	sim.poll();
	CHECK(log.m_log.size() == 2 && log.m_log[1].at == Sim::us(31));

	/* At one instant, DRIVE timers before READ ones, whatever their
	 * start order; a DRIVE started from a READ for that instant runs
	 * before the remaining READs
	 */
	log.m_log.clear();
	a.start(Sim::us(50), Sim::Timer::READ);
	b.start(Sim::us(50), Sim::Timer::READ);
	c.start(Sim::us(50));
	log.m_then = &d;
	log.m_then_at = Sim::us(50);
	sim.poll();
	CHECK(log.m_log.size() == 4);
	CHECK(log.m_log.size() == 4 && log.m_log[0].timer == &c && log.m_log[1].timer == &d &&
	      log.m_log[2].timer == &a && log.m_log[3].timer == &b);

	/* A destroyed timer leaves */
	{
		Sim::Timer e(&sim, &log);
		e.start(Sim::us(60));
	}
	CHECK(!sim.pending());
}

/* A port that writes down the edges it is told */
struct LogPort : public AdbBus::Port {
	struct Edge {
		Sim::time_ps_t	t;
		bool		level;
	};

	LogPort(AdbBus *bus, const char *name)
		: AdbBus::Port(bus, name), m_release_on_low(nullptr) { }

	virtual void edge(Sim::time_ps_t t, bool level)
	{
		m_edges.push_back({ t, level });
		if (!level && m_release_on_low) {
			AdbBus::Port *p = m_release_on_low;
			m_release_on_low = nullptr;
			p->pull(false);
		}
	}

	std::vector<Edge>	m_edges;
	/* Let go of that port when the line goes low */
	AdbBus::Port *		m_release_on_low;
};

/* Pulls or lets go of a port at a set time */
struct Pulse : public Sim::Timer::Client {
	Pulse(Sim::Scheduler *sim, AdbBus::Port *port, bool low, Sim::time_ps_t at)
		: m_port(port), m_low(low), m_timer(sim, this)
		{ m_timer.start(at); }

	virtual void expired(Sim::Timer *timer) { m_port->pull(m_low); }

	AdbBus::Port *	m_port;
	bool		m_low;
	Sim::Timer	m_timer;
};

static void run(Sim::Scheduler *sim)
{
	while (sim->pending())
		sim->poll();
}

static void test_wired_and()
{
	Sim::Scheduler sim(Sim::Scheduler::PACE_FAST);
	AdbBus bus(&sim);
	LogPort p1(&bus, "p1"), p2(&bus, "p2");

	CHECK(bus.level());

	Pulse a(&sim, &p1, true, Sim::us(10));
	Pulse b(&sim, &p2, true, Sim::us(20));
	Pulse c(&sim, &p1, false, Sim::us(30));
	Pulse d(&sim, &p2, false, Sim::us(40));
	run(&sim);

	/* Low when p1 pulls, high when p2, the last, lets go. Both told */
	for (LogPort *p : { &p1, &p2 }) {
		CHECK(p->m_edges.size() == 2);
		CHECK(p->m_edges[0].t == Sim::us(10) && !p->m_edges[0].level);
		CHECK(p->m_edges[1].t == Sim::us(40) && p->m_edges[1].level);
	}
	CHECK(bus.level());
	CHECK(!p1.pulling() && !p2.pulling());

	/* Pulling twice, letting go twice: no change */
	p1.m_edges.clear();
	p1.pull(true);
	p1.pull(true);
	p1.pull(false);
	p1.pull(false);
	CHECK(p1.m_edges.size() == 2);
}

static void test_rise_time()
{
	Sim::Scheduler sim(Sim::Scheduler::PACE_FAST);
	AdbBus bus(&sim, Sim::us(2));
	LogPort p1(&bus, "p1"), p2(&bus, "p2");

	/* High 2 us after the release */
	Pulse a(&sim, &p1, true, Sim::us(10));
	Pulse b(&sim, &p1, false, Sim::us(20));
	run(&sim);
	CHECK(p1.m_edges.size() == 2);
	CHECK(p1.m_edges[1].t == Sim::us(22) && p1.m_edges[1].level);

	/* Pulled again while rising: it never got high */
	p1.m_edges.clear();
	Pulse c(&sim, &p1, true, Sim::us(30));
	Pulse d(&sim, &p1, false, Sim::us(40));
	Pulse e(&sim, &p2, true, Sim::us(41));
	Pulse f(&sim, &p2, false, Sim::us(50));
	run(&sim);
	CHECK(p1.m_edges.size() == 2);
	CHECK(p1.m_edges[0].t == Sim::us(30) && !p1.m_edges[0].level);
	CHECK(p1.m_edges[1].t == Sim::us(52) && p1.m_edges[1].level);
}

static void test_change_from_edge()
{
	Sim::Scheduler sim(Sim::Scheduler::PACE_FAST);
	AdbBus bus(&sim);
	LogPort p1(&bus, "p1"), p2(&bus, "p2"), p3(&bus, "p3");

	/* p2 lets go of p1 as soon as it is told the line is low: every
	 * port is told low, then high
	 */
	p2.m_release_on_low = &p1;
	p1.pull(true);
	CHECK(bus.level());
	for (LogPort *p : { &p1, &p2, &p3 }) {
		CHECK(p->m_edges.size() == 2);
		CHECK(!p->m_edges[0].level && p->m_edges[1].level);
	}
}

static std::string read_file(const char *path)
{
	std::string s;
	FILE *f = fopen(path, "r");
	if (!f)
		return s;
	char buf[256];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		s.append(buf, n);
	fclose(f);
	return s;
}

static void test_trace()
{
	const char *path = "test_sim_bus.vcd";

	{
		Sim::Scheduler sim(Sim::Scheduler::PACE_FAST);
		AdbBus bus(&sim, Sim::ns(500));
		LogPort host(&bus, "host"), kbd(&bus, "kbd");

		CHECK(bus.trace(path));
		Pulse a(&sim, &host, true, Sim::us(1));
		Pulse b(&sim, &kbd, true, Sim::us(2));
		Pulse c(&sim, &host, false, Sim::us(3));
		Pulse d(&sim, &kbd, false, Sim::us(4));
		run(&sim);
	}

	const char *expect =
		"$timescale 1ps $end\n"
		"$scope module adb $end\n"
		"$var wire 1 ! line $end\n"
		"$var wire 1 \" host $end\n"
		"$var wire 1 # kbd $end\n"
		"$upscope $end\n"
		"$enddefinitions $end\n"
		"#0\n"
		"$dumpvars\n"
		"1!\n"
		"0\"\n"
		"0#\n"
		"$end\n"
		"#1000000\n"
		"1\"\n"
		"0!\n"
		"#2000000\n"
		"1#\n"
		"#3000000\n"
		"0\"\n"
		"#4000000\n"
		"0#\n"
		"#4500000\n"
		"1!\n";
	std::string got = read_file(path);
	CHECK(got == expect);
	if (got != expect)
		printf("--- got:\n%s--- expected:\n%s", got.c_str(), expect);
}

static uint64_t wall_us()
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000u + t.tv_nsec / 1000u;
}

static void test_realtime()
{
	Sim::Scheduler sim(Sim::Scheduler::PACE_REALTIME);
	TimerLog log(&sim);
	Sim::Timer a(&sim, &log);

	a.start(Sim::ms(5));
	uint64_t start = wall_us();
	unsigned int polls = 0;
	while (sim.pending()) {
		uint64_t before = wall_us();
		sim.poll();
		/* Never holds the loop much longer than a millisecond */
		CHECK(wall_us() - before < 3000);
		polls++;
	}
	uint64_t took = wall_us() - start;
	CHECK(took >= 4900);
	CHECK(polls > 1);
	CHECK(log.m_log.size() == 1 && log.m_log[0].at == Sim::ms(5));

	/* With nothing due, simulated time follows the wall clock */
	Sim::time_ps_t then = sim.now();
	for (int i = 0; i < 3; i++)
		sim.poll();
	CHECK(sim.now() > then);
}

int main()
{
	test_timers();
	test_wired_and();
	test_rise_time();
	test_change_from_edge();
	test_trace();
	test_realtime();
	return test_result();
}
