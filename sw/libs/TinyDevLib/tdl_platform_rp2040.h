#ifndef _TDL_PLATFORM_RP2040_H
#define _TDL_PLATFORM_RP2040_H

#include <stdlib.h>
#include <type_traits>

#include "pico/time.h"
#include "pico/rand.h"

namespace Tdl {

	/*
	 * This is a simplified time respresentation, definitely simpler than
	 * std::chrono and which can convert to a very simple wrapper around
	 * the Pico SDK absolute_time_t.
	 *
	 * In order to fit with the Pico SDK API "restrictions" we don't allow
	 * arithmetic operators on timestamps.
	 */

	/* This represents a timestamp value */
	class TimeStamp {
	public:
		TimeStamp(absolute_time_t t = nil_time) : m_time(t) { }

		/* Capture "now" */
		static inline TimeStamp now()
			{ return TimeStamp(get_absolute_time()); }

		/* Convert to an absolute value */
		inline uint64_t get_us() const
			{ return to_us_since_boot(m_time); }
		inline uint64_t get_ms() const
			{ return to_ms_since_boot(m_time); }

		/* Create from an absolute us value */
		static inline TimeStamp from_us(uint64_t time_us)
		{
			absolute_time_t t;
			update_us_since_boot(&t, time_us);
			return TimeStamp(t);
		}
		static inline TimeStamp from_ms(uint64_t time_ms)
		{
			absolute_time_t t;
			update_us_since_boot(&t, time_ms * 1000);
			return TimeStamp(t);
		}

		/* Add a (unsigned) delay */
		inline TimeStamp & add_us(uint64_t delay_us)
			{ m_time = delayed_by_us(m_time, delay_us); return *this; }
		inline TimeStamp & add_ms(uint64_t delay_ms)
			{ m_time = delayed_by_ms(m_time, delay_ms); return *this; }

		/* Equivalent to TimeStamp::now().add_us(delay) */
		static inline TimeStamp timeout_us(uint64_t timeout_us)
			{ return TimeStamp(make_timeout_time_us(timeout_us)); }
		static inline TimeStamp timeout_ms(uint64_t timeout_ms)
			{ return TimeStamp(make_timeout_time_ms(timeout_ms)); }
		inline bool reached()
			{ return time_reached(m_time); }

		/* Difference between timestamps (parameter - this) */
		inline int64_t diff_us(const TimeStamp &t) const
			{ return absolute_time_diff_us(m_time, t.m_time); }
		inline int64_t diff_ms(const TimeStamp &t) const
		{
			int64_t d = absolute_time_diff_us(m_time, t.m_time);
			int64_t d1 = d / 1000;

			/* Less than 1 ms apart still isn't "the same time" */
			if (d1 == 0 && d != 0)
				return d < 0 ? -1 : 1;
			return d1;
		}

		/* Assignment from a raw value; a copy is the compiler's, so a TimeStamp
		 * copies as the integer it holds
		 */
		TimeStamp & operator = (const absolute_time_t &t)
			{ m_time = t; return *this; }
		explicit operator absolute_time_t() const
			{ return m_time; }

		/* Comparisons */
		bool operator == (const TimeStamp &t) const
			{ return m_time == t.m_time; }
		bool operator != (const TimeStamp &t) const
			{ return m_time != t.m_time; }
		
	private:
		absolute_time_t m_time;
	};
	static_assert(std::is_trivially_copyable<TimeStamp>::value,
		      "a TimeStamp copies as the integer it holds");

	static inline void sleep_ms(uint64_t ms) { ::sleep_ms(ms); } 

	static inline void sleep_us(uint64_t us) { ::sleep_us(us); }

	/* The wall clock: here the same as the default one, above (see
	 * tdl_platform_linux.h for the simulator's)
	 */
	static inline uint64_t wall_time_us() { return time_us_64(); }

	static inline void wall_sleep_us(uint64_t us) { ::sleep_us(us); }

	/* Random numbers: the chip's generator (pico_rand) */
	static inline uint32_t rand32() { return get_rand_32(); }

	/* Run the application. Call it from main(): it sets up core 0
	 * (tdl_core.h), then calls app_main (the simulator does more, see
	 * tdl_platform_sim.h)
	 */
	int run(int (*app_main)(int, char **), int argc, char **argv);
};

#endif /* _TDL_PLATFORM_RP2040_H */
