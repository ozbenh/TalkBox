/*
 * The simulated board (tdl_sim_board.h): nets, models, clocked objects,
 * wake-ups, and its two threading modes
 */
#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

#include "check.h"
#include "tdl_core.h"
#include "tdl_sim_board.h"

using namespace Tdl;
using namespace Tdl::Sim;

/* y = a AND b */
struct AndGate : public Model {
	AndGate(Board *board, Net *na, Net *nb, Net *ny)
		: Model(board), a(na, "and.a", Pin::HIZ, this),
		  b(nb, "and.b", Pin::HIZ, this), y(ny, "and.y", Pin::DRIVE_LOW) { }

	virtual void tick(unsigned int reasons)
	{
		ticks++;
		y.set(a.high() && b.high() ? Pin::DRIVE_HIGH : Pin::DRIVE_LOW);
	}

	Pin		a, b, y;
	unsigned int	ticks = 0;
};

/* The gate's inputs pulled low, and driven by the test (another thread
 * than the board's, as far as the board knows)
 */
struct AndBench {
	AndBench(Board *board)
		: na(board, "a"), nb(board, "b"), ny(board, "y"),
		  ra(&na, "Ra", Pin::PULL_LOW), rb(&nb, "Rb", Pin::PULL_LOW),
		  da(&na, "drv.a"), db(&nb, "drv.b"),
		  gate(board, &na, &nb, &ny) { }

	Net		na, nb, ny;
	Pin		ra, rb, da, db;
	AndGate		gate;
};

/* Polled from the test's thread, as from a core's poll loop: the gate
 * follows its inputs within the instant, at no simulated time
 */
static void test_board_and()
{
	Board board(Scheduler::PACE_FAST);
	AndBench t(&board);

	board.poll();
	CHECK(t.ny.level() == Net::LOW && t.na.level() == Net::LOW);
	t.da.set(Pin::DRIVE_HIGH);
	board.poll();
	CHECK(t.ny.level() == Net::LOW && t.na.level() == Net::HIGH);
	t.db.set(Pin::DRIVE_HIGH);
	/* A core's read, before the board has run: computed from the pins */
	CHECK(t.nb.get() && !t.ny.get());
	board.poll();
	CHECK(t.ny.level() == Net::HIGH && t.ny.get());
	t.da.set(Pin::HIZ);
	board.poll();
	CHECK(t.na.level() == Net::LOW && t.ny.level() == Net::LOW);
	CHECK(board.now() == 0);
	CHECK(board.conflicts() == 0 && board.undefined() == 0 && board.unsettled() == 0);
}

/* Notes when a net changes */
struct Probe : public Model {
	Probe(Board *board, Net *n) : Model(board), pin(n, "probe", Pin::HIZ, this) { }

	virtual void tick(unsigned int reasons)
	{
		if (reasons & REASON_PIN)
			changes.push_back(board()->now());
	}

	Pin			pin;
	std::vector<time_ps_t>	changes;
};

/* Opposite drives, a floating net */
static void test_board_levels()
{
	Board board(Scheduler::PACE_FAST);
	Net n(&board, "fight"), f(&board, "float"), u(&board, "unread");
	Pin p1(&n, "p1", Pin::DRIVE_HIGH), p2(&n, "p2", Pin::DRIVE_LOW);
	Pin r(&n, "r", Pin::PULL_HIGH), q(&f, "q"), v(&u, "v");
	/* Floating is logged on a net a model reads, not on one nobody does */
	Probe probe(&board, &f);

	board.poll();
	CHECK(n.level() == Net::UNDEFINED && f.level() == Net::UNDEFINED);
	CHECK(board.conflicts() == 1 && board.undefined() == 1);
	CHECK(n.get() == UNDEFINED_READ);
	/* Logged once each time it becomes undefined */
	board.poll();
	CHECK(board.conflicts() == 1);
	p2.set(Pin::HIZ);
	board.poll();
	CHECK(n.level() == Net::HIGH);
	p1.set(Pin::HIZ);
	board.poll();
	CHECK(n.level() == Net::HIGH);
	q.set(Pin::PULL_LOW);
	board.poll();
	CHECK(f.level() == Net::LOW);
	p2.set(Pin::DRIVE_LOW);
	p1.set(Pin::DRIVE_HIGH);
	board.poll();
	CHECK(board.conflicts() == 2);
}

/* y = NOT a, with a and y the same net: never settles */
struct Loop : public Model {
	Loop(Board *board, Net *n)
		: Model(board), in(n, "loop.in", Pin::HIZ, this),
		  out(n, "loop.out", Pin::DRIVE_LOW) { }

	virtual void tick(unsigned int reasons)
	{
		out.set(in.high() ? Pin::DRIVE_LOW : Pin::DRIVE_HIGH);
	}

	Pin	in, out;
};

static void test_board_loop()
{
	Board board(Scheduler::PACE_FAST);
	Net n(&board, "loop");
	Loop l(&board, &n);

	board.poll();
	CHECK(board.unsettled() == 1);
}

/* Records its ticks */
struct Recorder : public Model {
	Recorder(Board *board) : Model(board), w0(this, 0), w1(this, 1) { }

	virtual void tick(unsigned int reasons)
	{
		times.push_back(board()->now());
		why.push_back(reasons);
	}

	Wakeup				w0, w1;
	std::vector<time_ps_t>		times;
	std::vector<unsigned int>	why;
};

static void run_until(Board *board, time_ps_t t)
{
	while (board->now() < t && board->scheduler()->pending())
		board->poll();
}

/* Periodic wake-ups land on the frequency's edges from time 0, and two
 * at the same time make one tick
 */
static void test_board_wakeup()
{
	Board board(Scheduler::PACE_FAST);
	Recorder r(&board), s(&board);

	r.w0.every(1000000);
	r.w1.at(us(3));
	s.w0.every(1000000);
	run_until(&board, us(5));
	r.w0.cancel();
	s.w0.cancel();

	CHECK(r.times.size() == 5 && s.times.size() == 5);
	for (unsigned int i = 0; i < r.times.size() && i < 5; i++) {
		CHECK(r.times[i] == us(i + 1) && s.times[i] == us(i + 1));
		unsigned int want = Object::reason_wakeup(0) |
			(i == 2 ? Object::reason_wakeup(1) : 0);
		CHECK(r.why[i] == want);
	}

	/* 3 MHz: not a whole number of picoseconds, no drift */
	Recorder t(&board);
	time_ps_t start = board.now();
	t.w0.every(3000000);
	run_until(&board, start + ms(1));
	t.w0.cancel();
	CHECK(t.times.size() == 3000);
	CHECK(t.times.back() == ms(1) + start);
}

/* A two-flop synchronizer: a change seen at the first edge after it, out
 * one edge later; stopped once caught up
 */
struct Sync : public Clocked {
	Sync(Clk *clk, Net *in_net, Net *out_net)
		: Clocked(clk), in(in_net, "sync.in", Pin::HIZ, this),
		  out(out_net, "sync.out", Pin::DRIVE_LOW) { }

	virtual void clock(uint64_t edge)
	{
		bool i = in.high();

		clocks++;
		f2 = f1;
		f1 = i;
		out.set(f2 ? Pin::DRIVE_HIGH : Pin::DRIVE_LOW);
		set_countdown(f1 != i || f2 != f1 ? 1 : 0);
	}

	Pin		in, out;
	bool		f1 = false, f2 = false;
	unsigned int	clocks = 0;
};

/* Drives a net high at a given time */
struct Stimulus : public Model {
	Stimulus(Board *board, Net *n, time_ps_t at)
		: Model(board), pin(n, "stim", Pin::DRIVE_LOW), w(this, 0) { w.at(at); }

	virtual void tick(unsigned int reasons)	{ pin.set(Pin::DRIVE_HIGH); }

	Pin	pin;
	Wakeup	w;
};

static void test_board_clocked()
{
	Board board(Scheduler::PACE_FAST);
	Clk clk(&board, 100000000);
	Net in(&board, "in"), out(&board, "out");
	Sync sync(&clk, &in, &out);
	Probe probe(&board, &out);
	Stimulus stim(&board, &in, ns(1005));

	CHECK(clk.edge_time(101) == ns(1010) && clk.edge_after(ns(1010)) == 102);
	board.poll();
	run_until(&board, ns(2000));
	/* 1005: in high; 1010: first flop; 1020: out. And once at 10 ns,
	 * woken by its input settling low at 0
	 */
	CHECK(probe.changes.size() >= 1 && probe.changes.back() == ns(1020));
	CHECK(sync.clocks == 3);
	CHECK(out.level() == Net::HIGH && !board.scheduler()->pending());
}

/* On a thread of its own: the test's writes are seen, and the gate
 * follows
 */
static bool wait_for(std::atomic<bool> *done)
{
	for (int i = 0; i < 2000 && !done->load(); i++)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	return done->load();
}

static void test_board_thread()
{
	Board board(Scheduler::PACE_REALTIME);
	AndBench t(&board);
	std::atomic<bool> high(false);

	board.start_thread();
	t.da.set(Pin::DRIVE_HIGH);
	t.db.set(Pin::DRIVE_HIGH);
	std::thread([&]() {
		for (int i = 0; i < 2000 && t.ny.level() != Net::HIGH; i++)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		high = t.ny.level() == Net::HIGH;
	}).join();
	CHECK(high);
	board.stop();
}

/* Marks from another thread, while the board ticks: none lost */
struct Counter : public Model {
	Counter(Board *board) : Model(board) { }

	virtual void tick(unsigned int reasons)
	{
		if (reasons & REASON_EXTERNAL)
			seen.store(posted.load(std::memory_order_acquire));
		ticks++;
	}

	std::atomic<unsigned int>	posted{0};
	std::atomic<unsigned int>	seen{0};
	unsigned int			ticks = 0;
};

static void test_board_marks()
{
	const unsigned int N = 200000;
	Board board(Scheduler::PACE_FAST);
	Counter c(&board);
	std::atomic<bool> done(false);

	board.start_thread();
	std::thread([&]() {
		for (unsigned int i = 0; i < N; i++) {
			c.posted.fetch_add(1, std::memory_order_release);
			c.mark();
		}
	}).join();
	std::thread([&]() {
		for (int i = 0; i < 2000 && c.seen.load() != N; i++)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		done = c.seen.load() == N;
	}).join();
	CHECK(wait_for(&done));
	board.stop();
	CHECK(c.ticks > 0 && c.ticks <= N);
}

static const struct {
	const char	*name;
	void		(*fn)();
} tests[] = {
	{ "and",	test_board_and },
	{ "levels",	test_board_levels },
	{ "loop",	test_board_loop },
	{ "wakeup",	test_board_wakeup },
	{ "clocked",	test_board_clocked },
	{ "thread",	test_board_thread },
	{ "marks",	test_board_marks },
};

int main(int argc, char **argv)
{
	Core::boot();
	for (const auto &t : tests) {
		bool wanted = argc < 2;

		for (int i = 1; i < argc; i++)
			wanted |= !strcmp(argv[i], t.name);
		if (!wanted)
			continue;
		int before = g_fails;
		t.fn();
		printf("%-8s %s\n", t.name, g_fails == before ? "ok" : "FAILED");
	}
	return test_result();
}
