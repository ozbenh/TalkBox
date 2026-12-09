#include "tdl_common.h"

#include <time.h>

/* Absolute system time (monotonic) in nanoseconds */
uint64_t Tdl::get_time_ns()
{
#if TDL_PLATFORM == TDL_PLATFORM_SIM && TDL_SIM_SIMULATED_TIME
	return Sim::clock_us() * 1000u;
#endif

	/* I could use std::chrono but it's a bloody mess */
	struct timespec tp;

	/* What to do on error ? TBD... */
	if (clock_gettime(CLOCK_MONOTONIC, &tp) != 0)
		return 0;

	return ((uint64_t)tp.tv_sec) * 1000000000u + tp.tv_nsec;
}

#include <random>

namespace {
#if TDL_PLATFORM == TDL_PLATFORM_SIM
	std::mt19937 s_rand;
#else
	std::mt19937 s_rand{std::random_device{}()};
#endif
}

uint32_t Tdl::rand32()
{
	return s_rand();
}

#if TDL_PLATFORM == TDL_PLATFORM_SIM
void Tdl::Sim::seed_rand(uint64_t seed)
{
	s_rand.seed(seed);
}
#endif
