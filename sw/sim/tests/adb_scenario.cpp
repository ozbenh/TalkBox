/*
 * Plays a fixed host waveform against keyboard models and writes the bus
 * as a VCD: for comparing the models with other simulations of the same
 * scenario. Not a test by itself.
 *
 *	adb_scenario <scenario> <out.vcd>
 *
 * The scenario, one item a line, times in microseconds (decimals allowed),
 * '#' starts a comment:
 *
 *	device <name> <3501|0115> <ppm> <power-on>
 *	at <t>			the host's next item starts at t
 *	low <d>			the host pulls the line for d
 *	high <d>		the host lets go for d
 *	bits <hex> <n> [<l0> <h0> <l1> <h1>]
 *				n bits, most significant first; a 0 is l0 low
 *				then h0 high (65, 35), a 1 l1 then h1 (35, 65)
 *	cmd <hex> [<att> <sync> <stop>]
 *				attention (800), sync (65), 8 bits, stop (65)
 *	end <t>			run until t
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "tdl_core.h"
#include "sim.h"
#include "adb_bus.h"
#include "kbd_a9m.h"

static Sim::time_ps_t us(double v)
{
	return (Sim::time_ps_t)(v * 1e6 + 0.5);
}

/* The host: pulls and releases at fixed times */
struct WaveHost : public AdbBus::Port, public Sim::Timer::Client {
	struct Point {
		Sim::time_ps_t	t;
		bool		low;
	};

	WaveHost(AdbBus *bus) : AdbBus::Port(bus, "host"), m_timer(bus->sim(), this), m_next(0) { }

	void start()
	{
		if (!m_points.empty())
			m_timer.start(m_points[0].t);
	}

	virtual void expired(Sim::Timer *t)
	{
		Point p = m_points[m_next++];
		pull(p.low);
		if (m_next < m_points.size())
			m_timer.start(m_points[m_next].t);
	}

	std::vector<Point>	m_points;
	Sim::Timer		m_timer;
	size_t			m_next;
};

struct Stopper : public Sim::Timer::Client {
	bool stopped = false;
	virtual void expired(Sim::Timer *t) { stopped = true; }
};

int main(int argc, char **argv)
{
	/* What run() would do: this thread is core 0 */
	Tdl::Core::boot();
	if (argc != 3) {
		fprintf(stderr, "usage: %s <scenario> <out.vcd>\n", argv[0]);
		return 2;
	}
	FILE *f = fopen(argv[1], "r");
	if (!f) {
		perror(argv[1]);
		return 1;
	}

	Sim::Scheduler sim(Sim::Scheduler::PACE_FAST);
	AdbBus bus(&sim);
	std::vector<KbdA9M *> kbds;
	WaveHost *host = nullptr;
	std::vector<WaveHost::Point> points;
	double t = 0, end = 0;
	char line[256];
	int lineno = 0;

	auto low = [&](double d) {
		points.push_back({ us(t), true });
		t += d;
		points.push_back({ us(t), false });
	};
	auto bits = [&](unsigned long v, int n, double l0, double h0, double l1, double h1) {
		for (int i = n - 1; i >= 0; i--) {
			bool one = (v >> i) & 1;
			low(one ? l1 : l0);
			t += one ? h1 : h0;
		}
	};

	while (fgets(line, sizeof(line), f)) {
		lineno++;
		char *hash = strchr(line, '#');
		if (hash)
			*hash = 0;
		char word[32], name[64], model[16];
		if (sscanf(line, "%31s", word) != 1)
			continue;
		double a, b, c, d;
		unsigned long v;
		int n;

		if (!strcmp(word, "device")) {
			int ppm;
			if (sscanf(line, "%*s %63s %15s %d %lf", name, model, &ppm, &a) != 4)
				goto bad;
			KbdA9M::Config cfg = { strcmp(model, "0115") ? KbdA9M::A9M3501 : KbdA9M::A9M0115,
					       ppm, us(a), false };
			/* The port keeps the name: it lives as long as the program */
			kbds.push_back(new KbdA9M(&bus, strdup(name), &cfg));
		} else if (!strcmp(word, "at")) {
			if (sscanf(line, "%*s %lf", &t) != 1)
				goto bad;
		} else if (!strcmp(word, "low")) {
			if (sscanf(line, "%*s %lf", &a) != 1)
				goto bad;
			low(a);
		} else if (!strcmp(word, "high")) {
			if (sscanf(line, "%*s %lf", &a) != 1)
				goto bad;
			t += a;
		} else if (!strcmp(word, "bits")) {
			int k = sscanf(line, "%*s %lx %d %lf %lf %lf %lf", &v, &n, &a, &b, &c, &d);
			if (k == 2)
				bits(v, n, 65, 35, 35, 65);
			else if (k == 6)
				bits(v, n, a, b, c, d);
			else
				goto bad;
		} else if (!strcmp(word, "cmd")) {
			double att = 800, sync = 65, stop = 65;
			int k = sscanf(line, "%*s %lx %lf %lf %lf", &v, &att, &sync, &stop);
			if (k != 1 && k != 4)
				goto bad;
			low(att);
			t += sync;
			bits(v, 8, 65, 35, 35, 65);
			low(stop);
		} else if (!strcmp(word, "end")) {
			if (sscanf(line, "%*s %lf", &end) != 1)
				goto bad;
		} else {
			goto bad;
		}
		continue;
bad:
		fprintf(stderr, "%s:%d: can't read this line\n", argv[1], lineno);
		return 1;
	}
	fclose(f);

	host = new WaveHost(&bus);
	host->m_points = points;
	if (!bus.trace(argv[2])) {
		perror(argv[2]);
		return 1;
	}
	host->start();

	Stopper stop;
	Sim::Timer stop_timer(&sim, &stop);
	stop_timer.start(us(end));
	while (!stop.stopped)
		sim.poll();

	delete host;
	for (KbdA9M *k : kbds)
		delete k;
	return 0;
}
