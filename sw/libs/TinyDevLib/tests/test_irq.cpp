/*
 * The simulator's interrupts: delivered with a signal to their core's
 * thread, masked in software, raised by board models after the instant
 * settles (tdl_core_thread.cpp, tdl_interrupt.h)
 */
#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <thread>
#include <vector>

#include "check.h"
#include "tdl_core.h"
#include "tdl_gpio_sim.h"
#include "tdl_interrupt.h"
#include "tdl_interrupt_gpio.h"
#include "tdl_sim_board.h"
#include "tdl_timer.h"

using namespace Tdl;
using namespace Tdl::Sim;

/* An interrupt with nothing behind it: tests raise it by hand */
struct TestIrq : public Interrupt {
	~TestIrq() { shutdown(); }

	virtual void	hw_enable(bool on) { }
	virtual void	hw_set_priority(unsigned int level) { }

	virtual void	handler()
	{
		Core *c = Core::current();
		Board *b = Board::get();

		on_core = c ? c->num() : 99;
		if (masked && masked->load())
			bad++;
		if (b && b->inside())
			inside++;
		count++;
	}

	std::atomic<unsigned int>	count{0};
	std::atomic<unsigned int>	on_core{99};
	std::atomic<unsigned int>	bad{0};
	std::atomic<unsigned int>	inside{0};
	std::atomic<bool> *		masked = nullptr;
};

/*
 * Core 1, shared by the tests (a core starts once): it runs the jobs it
 * is given, one at a time
 */
static std::atomic<std::function<void()> *> s_job;
static std::atomic<bool> s_job_done;
static std::atomic<bool> s_quit, s_gone;

static void core1_main(void *ctx)
{
	while (!s_quit) {
		std::function<void()> *job = s_job.exchange(nullptr);
		if (job) {
			(*job)();
			s_job_done = true;
		} else {
			std::this_thread::yield();
		}
	}
	s_gone = true;
}

/* Hand core 1 a job, and wait for it if asked */
static bool s_started;

static void on_core1(std::function<void()> *job, bool wait = true)
{
	if (!s_started) {
		s_started = Core::start_secondary(1, core1_main, nullptr) != nullptr;
		TDL_ASSERT(s_started);
	}
	s_job_done = false;
	s_job = job;
	while (wait && !s_job_done)
		std::this_thread::yield();
}

static void wait_job()
{
	while (!s_job_done)
		std::this_thread::yield();
}

static bool wait_count(std::atomic<unsigned int> *n, unsigned int want)
{
	for (int i = 0; i < 2000 && n->load() < want; i++)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	return n->load() >= want;
}

/* Raised from core 0: the handler runs on core 1's thread */
static void test_irq_deliver()
{
	TestIrq *irq = nullptr;
	std::function<void()> make = [&]() { irq = new TestIrq(); irq->enable(); };
	std::function<void()> drop = [&]() { irq->disable(); delete irq; };

	on_core1(&make);
	irq->raise();
	CHECK(wait_count(&irq->count, 1));
	CHECK(irq->on_core == 1 && irq->count == 1);
	/* Disabled: raising does nothing */
	irq->disable();
	irq->raise();
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
	CHECK(irq->count == 1);
	on_core1(&drop);
}

/* Core 1 masked: nothing until it unmasks */
static void test_irq_mask()
{
	TestIrq *irq = nullptr;
	std::atomic<bool> masked(false), release(false);
	std::function<void()> make = [&]() {
		irq = new TestIrq();
		irq->masked = &masked;
		irq->enable();
	};
	std::function<void()> hold = [&]() {
		Core::irq_state_t s = Core::mask();
		/* Nested */
		Core::irq_state_t s2 = Core::mask();
		masked = true;
		while (!release)
			std::this_thread::yield();
		Core::unmask(s2);
		masked = false;
		Core::unmask(s);
	};
	std::function<void()> drop = [&]() { irq->disable(); delete irq; };

	on_core1(&make);
	on_core1(&hold, false);
	while (!masked)
		std::this_thread::yield();
	irq->raise();
	irq->raise();
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
	CHECK(irq->count == 0);
	release = true;
	wait_job();
	CHECK(wait_count(&irq->count, 1));
	/* Raised twice while pending: once */
	std::this_thread::sleep_for(std::chrono::milliseconds(10));
	CHECK(irq->count == 1 && irq->bad == 0 && irq->on_core == 1);
	on_core1(&drop);
}

/* Several threads raising while core 1 masks and unmasks: never run
 * masked, and the last raise always delivered
 */
static void test_irq_stress()
{
	TestIrq *irq = nullptr;
	std::atomic<bool> masked(false), stop(false);
	std::function<void()> make = [&]() {
		irq = new TestIrq();
		irq->masked = &masked;
		irq->enable();
	};
	std::function<void()> churn = [&]() {
		while (!stop) {
			Core::irq_state_t s = Core::mask();
			masked = true;
			for (int i = 0; i < 50; i++)
				std::atomic_signal_fence(std::memory_order_seq_cst);
			masked = false;
			Core::unmask(s);
		}
	};
	std::function<void()> drop = [&]() { irq->disable(); delete irq; };

	on_core1(&make);
	on_core1(&churn, false);
	std::thread raisers[3];
	for (std::thread &t : raisers)
		t = std::thread([&]() {
			for (int i = 0; i < 20000; i++) {
				irq->raise();
				if (!(i & 63))
					std::this_thread::yield();
			}
		});
	for (std::thread &t : raisers)
		t.join();
	stop = true;
	wait_job();

	unsigned int before = irq->count;
	irq->raise();
	CHECK(wait_count(&irq->count, before + 1));
	CHECK(irq->bad == 0 && irq->count >= 1 && irq->count <= 60001);
	on_core1(&drop);
}

/* A level GPIO interrupt fires again while the level holds, and stops
 * once the handler clears it. The board polled from core 0's loop.
 */
struct LevelBench {
	LevelBench() : drv(gpio_net(9), "drv", Pin::DRIVE_HIGH) { }

	static void handler(void *ctx, int id)
	{
		LevelBench *b = (LevelBench *)ctx;

		if (++b->calls == 3)
			b->drv.set(Pin::DRIVE_LOW);
	}

	Pin		drv;
	unsigned int	calls = 0;
};

static void test_irq_level()
{
	Board board(Scheduler::PACE_FAST);
	LevelBench b;
	InterruptGpio irq(GPIOPinSim(9), InterruptGpio::HIGH);

	irq.set_callback(LevelBench::handler, &b, 0);
	irq.enable();
	for (int i = 0; i < 10; i++)
		board.poll();
	CHECK(b.calls == 3);
	irq.disable();
}

/* A model raising a core 1 interrupt, at a time */
struct Raiser : public Model {
	Raiser(Board *board, Interrupt *irq, time_ps_t at)
		: Model(board), irq(irq), w(this, 0) { w.at(at); }

	virtual void tick(unsigned int reasons) { irq->raise(); }

	Interrupt *	irq;
	Wakeup		w;
};

/* The board on a thread of its own: a signal to core 1 */
static void test_irq_board_thread()
{
	Board board(Scheduler::PACE_FAST);
	TestIrq *irq = nullptr;
	std::function<void()> make = [&]() { irq = new TestIrq(); irq->enable(); };
	std::function<void()> drop = [&]() { irq->disable(); delete irq; };

	on_core1(&make);
	Raiser r(&board, irq, us(1));
	board.start_thread();
	CHECK(wait_count(&irq->count, 1));
	board.stop();
	CHECK(irq->on_core == 1 && irq->inside == 0);
	on_core1(&drop);
}

/* The board polled from core 1's loop: the handler runs there, after the
 * instant, not inside it
 */
static void test_irq_board_shared()
{
	Board board(Scheduler::PACE_FAST);
	TestIrq *irq = nullptr;
	Raiser *r = nullptr;
	std::atomic<bool> stop(false);
	std::function<void()> make = [&]() { irq = new TestIrq(); irq->enable(); };
	std::function<void()> run = [&]() {
		while (!stop)
			board.poll();
	};
	std::function<void()> drop = [&]() { irq->disable(); delete irq; };

	on_core1(&make);
	r = new Raiser(&board, irq, us(2));
	on_core1(&run, false);
	CHECK(wait_count(&irq->count, 1));
	stop = true;
	wait_job();
	CHECK(irq->on_core == 1 && irq->inside == 0 && irq->count == 1);
	delete r;
	on_core1(&drop);
}

/* Timers: the board polled from core 0's loop, the handler on core 0 */
struct TimerLog {
	static void handler(void *ctx, int id)
	{
		TimerLog *l = (TimerLog *)ctx;

		l->times.push_back(timer_now_us());
		if (l->rearm && l->times.size() < 4)
			l->rearm->start(timer_now_us() + 7);
	}

	std::vector<uint64_t>	times;
	OneShotTimer *		rearm = nullptr;
};

/* Something due at a time, so that a fast board stops there */
struct Stop : public Model {
	Stop(Board *board, uint64_t at_us) : Model(board), w(this, 0) { w.at(us(at_us)); }
	virtual void tick(unsigned int reasons) { }
	Wakeup w;
};

/* Run the board up to that time, and no further (a timer just started
 * needs a poll for its model to schedule it: one with nothing due runs
 * only what other threads marked, at the current time)
 */
static void poll_until(Board *board, uint64_t us_)
{
	Stop stop(board, us_);

	for (int i = 0; i < 1000 && timer_now_us() < us_; i++)
		board->poll();
}

static void test_irq_timers()
{
	Board board(Scheduler::PACE_FAST);
	{
		OneShotTimer t;
		TimerLog log;

		t.set_callback(TimerLog::handler, &log, 0);
		t.start(10);
		CHECK(t.armed());
		poll_until(&board, 20);
		CHECK(log.times.size() == 1 && log.times[0] == 10 && !t.armed());

		/* Cancelled, then started again: only the new deadline */
		t.start(30);
		poll_until(&board, 25);
		t.cancel();
		t.start(40);
		poll_until(&board, 60);
		CHECK(log.times.size() == 2 && log.times[1] == 40);

		/* A deadline already past fires at once */
		t.start(1);
		poll_until(&board, 61);
		CHECK(log.times.size() == 3 && log.times[2] == 60);

		/* Started again from its own handler */
		log.times.clear();
		log.rearm = &t;
		t.start(100);
		poll_until(&board, 200);
		CHECK(log.times.size() == 4 && log.times[0] == 100 && log.times[3] == 121);
	}
	{
		RepeatingTimer r;
		TimerLog log;
		uint64_t start = timer_now_us();

		r.set_callback(TimerLog::handler, &log, 0);
		r.start(5);
		poll_until(&board, start + 20);
		r.cancel();
		poll_until(&board, start + 40);
		CHECK(log.times.size() == 4);
		for (unsigned int i = 0; i < log.times.size(); i++)
			CHECK(log.times[i] == start + 5 * (i + 1));
	}
}

static const struct {
	const char	*name;
	void		(*fn)();
} tests[] = {
	{ "deliver",	test_irq_deliver },
	{ "mask",	test_irq_mask },
	{ "stress",	test_irq_stress },
	{ "level",	test_irq_level },
	{ "bthread",	test_irq_board_thread },
	{ "bshared",	test_irq_board_shared },
	{ "timers",	test_irq_timers },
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
	/* Core 1's thread ends before the process (valgrind would see it
	 * still there)
	 */
	if (s_started) {
		s_quit = true;
		while (!s_gone)
			std::this_thread::yield();
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
	return test_result();
}
