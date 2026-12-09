#ifndef _TDL_PLATFORM_LINUX_H
#define _TDL_PLATFORM_LINUX_H

#include <cstdint>
#include <type_traits>
#include <cstdlib>
#include <ctime>

#include <unistd.h>

namespace Tdl {

	/*
	 * Time comes from two clocks, possibly:
	 *
	 *  - the wall clock, always real time: wall_time_us(),
	 *    wall_sleep_us();
	 *  - the default clock: TimeStamp, get_time_ns(), sleep_ms() and
	 *    sleep_us(). The wall clock, but in the simulator built with
	 *    TDL_SIM_SIMULATED_TIME (tdl_platform_sim.h), where it is the
	 *    simulated clock.
	 */

	/* The wall clock, monotonic, in microseconds */
	static inline uint64_t wall_time_us()
	{
		struct timespec t = {0, 0};

		/* Ignore return value and assume (hope ?) that t is left
		 * untouched on error, though it doesn't really matter
		 */
		clock_gettime(CLOCK_MONOTONIC, &t);
		/* 64-bit math: unsigned long is 32 bits on a 32-bit Pi */
		return (uint64_t)t.tv_sec * 1000000u + t.tv_nsec / 1000u;
	}

	/* All of it: a signal (the simulator's interrupts) cuts usleep()
	 * short
	 */
	static inline void wall_sleep_us(uint64_t us)
	{
		uint64_t end = wall_time_us() + us;

		for (uint64_t now = wall_time_us(); now < end; now = wall_time_us())
			usleep(end - now);
	}

	/* Random numbers. On Linux, seeded from the system; in the
	 * simulator, seeded with a constant (Sim::seed_rand() for another),
	 * so that a run is the same every time
	 */
	uint32_t	rand32();

#if TDL_PLATFORM == TDL_PLATFORM_SIM && TDL_SIM_SIMULATED_TIME
	/* The simulated clock, for the default one (tdl_sim_sched.h) */
	namespace Sim {
		uint64_t	clock_us();
		void		clock_sleep_us(uint64_t us);
	};
#endif

	/*
	 * This is a simplified time respresentation, definitely simpler than
	 * std::chrono and which looks similar to the Pico SDK
	 *
	 * In order to fit with the Pico SDK API "restrictions" we don't allow
	 * arithmetic operators on timestamps.
	 *
	 * Implementation note: We store timestamp as microseconds which is
	 * the max precision of our API at the moment and matches the Pico.
	 *
	 * Sadly it does involve a division...
	 */

	/* This represents a timestamp value */
	class TimeStamp {
	public:
		TimeStamp(uint64_t usec = 0) : m_time(usec) { }

		/* Capture "now" */
		static inline TimeStamp now()
		{
#if TDL_PLATFORM == TDL_PLATFORM_SIM && TDL_SIM_SIMULATED_TIME
			return TimeStamp(Sim::clock_us());
#else
			return TimeStamp(wall_time_us());
#endif
		}

		/* Convert to an absolute value */
		inline uint64_t get_us() const	{ return m_time; }
		inline uint64_t get_ms() const	{ return m_time / 1000u; }

		/* Create from an absolute us value */
		static inline TimeStamp from_us(uint64_t time_us)
			{ return TimeStamp (time_us); }
		static inline TimeStamp from_ms(uint64_t time_ms)
			{ return TimeStamp (time_ms * 1000u); }

		/* Add a (unsigned) delay */
		inline TimeStamp & add_us(uint64_t delay_us)
			{ m_time += delay_us;  return *this; }
		inline TimeStamp & add_ms(uint64_t delay_ms)
			{ m_time += delay_ms * 1000u; return *this; }

		/* Equivalent to TimeStamp::now().delay_us(delay) */
		static inline TimeStamp timeout_us(uint64_t timeout_us)
			{ return TimeStamp::now().add_us(timeout_us); }
		static inline TimeStamp timeout_ms(uint64_t timeout_ms)
			{ return TimeStamp::now().add_ms(timeout_ms); }
		inline bool reached()
			{ return TimeStamp::now().m_time >= m_time; }

		/* Difference between timestamps (parameter - this) */
		inline int64_t diff_us(const TimeStamp &t) const
			{ return t.m_time - m_time; }
		inline int64_t diff_ms(const TimeStamp &t) const
		{
			int64_t d = t.m_time - m_time;
			int64_t d1 = d / 1000;

			/* Less than 1 ms apart still isn't "the same time" */
			if (d1 == 0 && d != 0)
				return d < 0 ? -1 : 1;
			return d1;
		}

		/* Assignment from a raw value; a copy is the compiler's, so a TimeStamp
		 * copies as the integer it holds
		 */
		TimeStamp & operator = (const uint64_t usec)
			{ m_time = usec; return *this; }

		/* Comparisons */
		bool operator == (const TimeStamp &t) const
			{ return m_time == t.m_time; }
		bool operator != (const TimeStamp &t) const
			{ return m_time != t.m_time; }
		
	private:
		uint64_t m_time; /* Microseconds monotonic timestamp */
	};
	static_assert(std::is_trivially_copyable<TimeStamp>::value,
		      "a TimeStamp copies as the integer it holds");

	/* Absolute system time (monotonic) in nanoseconds */
	uint64_t get_time_ns();

	/* Sleep functions */

	static inline void sleep_us(unsigned long long us)
	{
#if TDL_PLATFORM == TDL_PLATFORM_SIM && TDL_SIM_SIMULATED_TIME
		Sim::clock_sleep_us(us);
#else
		usleep(us);
#endif
	}

	static inline void sleep_ms(unsigned long long ms)
	{
		sleep_us(ms * 1000);
	}

#if TDL_PLATFORM == TDL_PLATFORM_LINUX
	/* Run the application. Call it from main(): it sets up core 0
	 * (tdl_core.h), then calls app_main (the simulator does more, see
	 * tdl_platform_sim.h)
	 */
	int run(int (*app_main)(int, char **), int argc, char **argv);
#endif
};

#endif /* _TDL_PLATFORM_LINUX_H */
