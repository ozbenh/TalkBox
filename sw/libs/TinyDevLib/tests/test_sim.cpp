/*
 * Tests of the simulator platform's parts that need no window (no SDL):
 * the simulated GPIOs, simulated time, the simulator lock and the
 * simulated cores.
 */
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "tdl_core.h"
#include "tdl_spinlock.h"
#include "tdl_common.h"
#include "tdl_gpio_sim.h"
#include "tdl_event_gpio.h"
#include "tdl_sim_sched.h"
#include "tdl_sim_board.h"

#include "check.h"

using namespace Tdl;

/* GPIOs on the board: the chip's pin drives or releases, pulls, and
 * the net's level is what every pin on it makes
 */
static void test_gpio()
{
	Sim::Board board(Sim::Scheduler::PACE_FAST);
	GPIOPin out = GPIOPinSim(3, gpio_output, true);
	GPIOPin in = GPIOPinSim(4);

	CHECK(out.get());
	out.set(false);
	CHECK(!out.get());
	/* Floating */
	CHECK(in.get() == Sim::UNDEFINED_READ);
	in.set_pull(gpio_pull_up);
	CHECK(in.get());
	{
		Sim::Pin drv(Sim::gpio_net(4), "drv", Sim::Pin::DRIVE_LOW);
		CHECK(!in.get());
		board.poll();
		CHECK(Sim::gpio_net(4)->level() == Sim::Net::LOW &&
		      Sim::gpio_net(3)->level() == Sim::Net::LOW);
	}
	board.poll();
	CHECK(in.get() && Sim::gpio_net(4)->level() == Sim::Net::HIGH);
	in.set_dir(gpio_output, false);
	CHECK(!in.get());
	CHECK(Sim::gpio_net(TDL_SIM_GPIO_COUNT) == nullptr);
	CHECK(board.conflicts() == 0);
}

/* Records the events it gets, as digits */
struct LogRecv : public EventReceiver {
	char log[32] = "";
	event_data_t data;
	bool event(const event_t &ev) override
	{
		size_t n = strlen(log);
		log[n] = '0' + ev.type;
		log[n + 1] = 0;
		data = ev.data;
		return true;
	}
};

/*
 * An interrupt event GPIO, active low: the net driven from another
 * thread, as the window does, the board noticing, and the events
 * arriving when the queue is polled. 1 active, 2 inactive.
 */
static void test_interrupt_gpio()
{
	Sim::Board board(Sim::Scheduler::PACE_FAST);
	PollLoop loop;
	AsyncEventQueue q;
	LogRecv r;
	Sim::Pin drv(Sim::gpio_net(7), "drv", Sim::Pin::DRIVE_HIGH);

	q.attach(&loop);
	board.poll();
	{
		InterruptEventGpio g(GPIOPinSim(7), false, &q, 2, &r, 1, 2);

		CHECK(!g.is_active());
		std::thread t([&drv]() { drv.set(Sim::Pin::DRIVE_LOW); });
		t.join();
		board.poll();
		CHECK(g.is_active() && !strcmp(r.log, ""));
		loop.poll();
		CHECK(!strcmp(r.log, "1") && r.data.ptr == static_cast<EventGpio *>(&g));

		drv.set(Sim::Pin::DRIVE_HIGH);
		board.poll();
		loop.poll();
		CHECK(!g.is_active() && !strcmp(r.log, "12"));
	}
	/* Gone: its watch too */
	drv.set(Sim::Pin::DRIVE_LOW);
	board.poll();
	loop.poll();
	CHECK(!strcmp(r.log, "12"));
}

/* A timer that logs its name and the time when it expires, and may
 * start another timer for the same instant
 */
struct LogTimer : public Sim::Timer::Client {
	LogTimer(Sim::Scheduler *sched, std::string *log, char name)
		: timer(sched, this), sched(sched), log(log), name(name), then(nullptr) { }

	virtual void expired(Sim::Timer *t)
	{
		*log += name;
		at = sched->now();
		if (then)
			then->timer.start(sched->now());
	}

	Sim::Timer		timer;
	Sim::Scheduler *	sched;
	std::string *		log;
	char			name;
	Sim::time_ps_t		at = 0;
	LogTimer *		then;	/* Started by this one, now, DRIVE */
};

/* Runs every timer, fast */
static void run_all(Sim::Scheduler *sched)
{
	while (sched->pending())
		sched->poll();
}

/*
 * Simulated time, fast: timers run in time order, and at one instant
 * DRIVE before READ, oldest start first; a DRIVE started by a READ for
 * the same instant runs before the other READs.
 */
static void test_sched_order()
{
	Sim::Scheduler sched(Sim::Scheduler::PACE_FAST);
	std::string log;
	LogTimer a(&sched, &log, 'a'), b(&sched, &log, 'b'), c(&sched, &log, 'c'),
		 d(&sched, &log, 'd'), e(&sched, &log, 'e'), f(&sched, &log, 'f');

	CHECK(sched.now() == 0 && !sched.pending());
	c.timer.start(Sim::us(5), Sim::Timer::READ);
	d.timer.start(Sim::us(5), Sim::Timer::READ);
	b.timer.start(Sim::us(5));
	a.timer.start(Sim::ns(1500));
	e.timer.start_in(Sim::ms(1));
	CHECK(sched.pending() && c.timer.running() && c.timer.when() == Sim::us(5));

	/* The first poll() runs the earliest instant only */
	sched.poll();
	CHECK(log == "a" && sched.now() == Sim::ns(1500) && a.at == Sim::ns(1500));
	CHECK(!a.timer.running());

	/* c, a READ, starts f, a DRIVE, at 5 us: f before d */
	c.then = &f;
	sched.poll();
	CHECK(log == "abcfd" && sched.now() == Sim::us(5) && f.at == Sim::us(5));

	run_all(&sched);
	CHECK(log == "abcfde" && sched.now() == Sim::ms(1));

	/* Moved, and cancelled */
	log.clear();
	a.timer.start_in(Sim::us(10));
	b.timer.start_in(Sim::us(20));
	a.timer.start_in(Sim::us(30));
	b.timer.cancel();
	CHECK(!b.timer.running());
	run_all(&sched);
	CHECK(log == "a" && sched.now() == Sim::ms(1) + Sim::us(30));

	/* A poll() with nothing to run changes nothing */
	sched.poll();
	CHECK(sched.now() == Sim::ms(1) + Sim::us(30));
}

/*
 * Simulated time, paced in real time: a timer doesn't run before the wall
 * clock reaches its time, and simulated time follows the wall clock
 * while nothing is due.
 */
static void test_sched_realtime()
{
	using Clock = std::chrono::steady_clock;
	Sim::Scheduler sched(Sim::Scheduler::PACE_REALTIME);
	std::string log;
	LogTimer a(&sched, &log, 'a');

	Clock::time_point start = Clock::now();
	a.timer.start(Sim::ms(5));
	while (log.empty())
		sched.poll();
	Clock::duration took = Clock::now() - start;
	CHECK(took >= std::chrono::milliseconds(5) && took < std::chrono::milliseconds(500));
	CHECK(a.at == Sim::ms(5));

	/* Nothing due: time goes on, with the wall clock */
	std::this_thread::sleep_for(std::chrono::milliseconds(10));
	sched.poll();
	CHECK(sched.now() >= Sim::ms(15) && sched.now() < Sim::ms(5000));
}

/* Another thread, taking the simulator lock */
struct LockProbe {
	LockProbe() : got(false), t([this]() { Sim::Lock l; got = true; }) { }
	~LockProbe() { t.join(); }

	/* Still waiting for it, after a moment ? */
	bool blocked()
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
		return !got;
	}

	std::atomic<bool>	got;
	std::thread		t;
};

/* Tells whether the lock is held while it runs */
struct LockedTimer : public Sim::Timer::Client {
	virtual void expired(Sim::Timer *t)
	{
		probe.reset(new LockProbe());
		locked = probe->blocked();
		/* Taken again under itself */
		Sim::Lock l;
		ran = true;
	}

	std::unique_ptr<LockProbe> probe;
	bool	locked = false;
	bool	ran = false;
};

/*
 * The simulator lock: it keeps other threads out while it is held, it
 * can be taken again by its holder, and timers run with it held.
 */
static void test_sim_lock()
{
	{
		LockProbe free;
		CHECK(!free.blocked());
	}
	{
		std::unique_ptr<LockProbe> p;
		{
			Sim::Lock l;
			{
				Sim::Lock again;
			}
			p.reset(new LockProbe());
			CHECK(p->blocked());
		}
		/* It gets it once let go */
		p.reset();
	}

	Sim::Scheduler sched(Sim::Scheduler::PACE_FAST);
	LockedTimer c;
	Sim::Timer t(&sched, &c);
	t.start(Sim::us(1));
	sched.poll();
	CHECK(c.ran && c.locked);
}

/*
 * The clock scheduler: the first one created, or the one set; none once
 * it is gone. The default clock stays the wall clock (no
 * TDL_SIM_SIMULATED_TIME here).
 */
static void test_sim_clock()
{
	CHECK(Sim::clock() == nullptr && Sim::clock_now() == 0);
	{
		Sim::Scheduler a(Sim::Scheduler::PACE_FAST);
		Sim::Scheduler b(Sim::Scheduler::PACE_FAST);
		std::string log;
		LogTimer t(&b, &log, 't');

		CHECK(Sim::clock() == &a);
		b.set_clock();
		CHECK(Sim::clock() == &b);
		t.timer.start(Sim::us(1500));
		b.poll();
		CHECK(Sim::clock_now() == Sim::us(1500) && Sim::clock_us() == 1500);
		CHECK(TimeStamp::now().get_us() > 1000000);
	}
	CHECK(Sim::clock() == nullptr);
}

/* What a secondary core saw, sent back to the test */
struct CoreCheck {
	std::atomic<unsigned int>	seen;
	std::atomic<bool>		done;
};

static void core_main(void *ctx)
{
	CoreCheck *c = (CoreCheck *)ctx;
	Core *self = Core::current();

	c->seen = self ? self->num() : 99;
	c->done = true;
}

/* Secondary cores: started once, seen as such by their own thread only;
 * a thread TDL didn't start isn't a core
 */
static void test_sim_cores()
{
	CoreCheck c1 = { { 99 }, { false } };
	bool other_is_core = true;

	CHECK(Core::current() && Core::current()->num() == 0);
	CHECK(Core::start_secondary(0, core_main, &c1) == nullptr);
	CHECK(Core::start_secondary(Core::count(), core_main, &c1) == nullptr);
	Core *core1 = Core::start_secondary(1, core_main, &c1);
	CHECK(core1 && core1->num() == 1);
	CHECK(Core::start_secondary(1, core_main, &c1) == nullptr);
	std::thread([&other_is_core]() { other_is_core = Core::current() != nullptr; }).join();
	while (!c1.done)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	CHECK(c1.seen == 1 && !other_is_core);
	CHECK(Core::current()->num() == 0);
}

/* Two cores counting under one spinlock lose no count */
struct SpinCount {
	Spinlock			lock;
	unsigned int			count;
	std::atomic<bool>		done;
};

static void spin_main(void *ctx)
{
	SpinCount *c = (SpinCount *)ctx;

	for (int i = 0; i < 100000; i++) {
		SpinlockGuardIrq g(&c->lock);
		c->count++;
	}
	c->done = true;
}

static void test_sim_spinlock()
{
	SpinCount c;

	c.count = 0;
	c.done = false;
	/* Core 1 was started by the cores test, if it ran: count on a
	 * thread then, which is just as concurrent (and joined, so that it
	 * is gone before the process exits)
	 */
	std::thread other;
	if (!Core::start_secondary(1, spin_main, &c))
		other = std::thread(spin_main, &c);
	for (int i = 0; i < 100000; i++) {
		SpinlockGuardIrq g(&c.lock);
		c.count++;
	}
	while (!c.done)
		std::this_thread::yield();
	if (other.joinable())
		other.join();
	CHECK(c.count == 200000);
}

/* Logs what it is told, as "<pin>:<level> ", and whether the lock was
 * held and on which thread
 */
static const struct {
	const char *name;
	void (*fn)();
} tests[] = {
	{ "gpio",	test_gpio },
	{ "intgpio",	test_interrupt_gpio },
	{ "sched",	test_sched_order },
	{ "schedrt",	test_sched_realtime },
	{ "simlock",	test_sim_lock },
	{ "clock",	test_sim_clock },
	{ "cores",	test_sim_cores },
	{ "spinlock",	test_sim_spinlock },
};

/* Runs all the tests, or only those named on the command line */
int main(int argc, char **argv)
{
	/* What run() would do: this thread is core 0 */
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
