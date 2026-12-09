/*
 * The simulator with the simulated clock as TDL's default one
 * (TDL_SIM_SIMULATED_TIME): TimeStamp, get_time_ns() and sleeps follow
 * the clock scheduler, while the wall clock stays real time.
 */
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#include "tdl_common.h"
#include "tdl_sim_sched.h"

#include "check.h"

using namespace Tdl;

#if !TDL_SIM_SIMULATED_TIME
#error test_simtime is built with TDL_SIM_SIMULATED_TIME
#endif

/* A thread polling a scheduler, as a simulated core would */
struct Runner {
	Runner(Sim::Scheduler *sched)
		: stop(false), t([this, sched]() {
			/* Yielding, so that under valgrind, which runs one
			 * thread at a time, the sleepers get their turn
			 */
			while (!stop) {
				sched->poll();
				std::this_thread::yield();
			}
		  }) { }
	~Runner() { stop = true; t.join(); }

	std::atomic<bool>	stop;
	std::thread		t;
};

/*
 * Fast: a sleep takes no real time, and the default clock is the
 * scheduler's
 */
static void test_fast()
{
	Sim::Scheduler sched(Sim::Scheduler::PACE_FAST);

	CHECK(Sim::clock() == &sched);
	CHECK(TimeStamp::now().get_us() == 0 && get_time_ns() == 0);

	Runner r(&sched);
	uint64_t wall = wall_time_us();
	TimeStamp end = TimeStamp::timeout_ms(500);
	CHECK(!end.reached());
	sleep_ms(500);
	CHECK(end.reached());
	CHECK(TimeStamp::now().get_us() == 500000 && get_time_ns() == 500000000u);
	sleep_us(250);
	CHECK(TimeStamp::now().get_us() == 500250);

	/* A minute goes by in much less (valgrind included) */
	sleep_ms(60000);
	CHECK(TimeStamp::now().get_us() == 60500250);
	CHECK(wall_time_us() - wall < 20000000);
}

/* Paced in real time: a sleep takes about as long on the wall clock */
static void test_realtime()
{
	Sim::Scheduler sched(Sim::Scheduler::PACE_REALTIME);
	Runner r(&sched);

	CHECK(Sim::clock() == &sched);
	uint64_t wall = wall_time_us();
	TimeStamp t0 = TimeStamp::now();
	sleep_ms(20);
	uint64_t took = wall_time_us() - wall;
	CHECK(t0.diff_ms(TimeStamp::now()) >= 20);
	CHECK(took >= 19000 && took < 500000);
}

static const struct {
	const char *name;
	void (*fn)();
} tests[] = {
	{ "fast",	test_fast },
	{ "realtime",	test_realtime },
};

/* Runs all the tests, or only those named on the command line */
int main(int argc, char **argv)
{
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
