#ifndef _TDL_CORE_H
#define _TDL_CORE_H

/*
 * The chip's CPU cores.
 *
 * TDL owns one Core object per core, in a table; the application never
 * creates or destroys one. Tdl::run() sets up core 0 on the thread that
 * runs app_main, and Core::start_secondary() starts the others. A core's
 * own thread fills in its slot before running its code, so Core::current()
 * answers from the first instruction.
 *
 * TDL doesn't know what a core runs: a poll loop, typically, with its
 * pollers. What is local to a core stays on it; only what is made to be
 * shared (tdl_shared_queue.h, tdl_shared_word.h, tdl_async_event.h)
 * crosses between them.
 *
 * Interrupts: mask() masks the calling core's interrupts, and unmask()
 * restores the state mask() returned, so the two nest:
 *
 *	Core::irq_state_t s = Core::mask();
 *	...
 *	Core::unmask(s);
 *
 * They mask the calling core only (tdl_spinlock.h for the other cores).
 *
 * On the Pico: the SDK's save_and_disable_interrupts() and
 * restore_interrupts(), and multicore_launch_core1().
 *
 * In the simulator, and on Linux: a core is a thread. Threads TDL didn't
 * start (a library's, the window's) aren't cores: current() is nullptr
 * there, and they may only use what is made to cross threads (async
 * events, the Shared* objects, GPIO pins).
 */

#include <atomic>

#include "tdl_common.h"

#if TDL_PLATFORM == TDL_PLATFORM_RP2040
#include "hardware/sync.h"
#endif
#if TDL_PLATFORM == TDL_PLATFORM_SIM
#include <pthread.h>

#include "tdl_shared_queue.h"
#endif

/* The simulator's interrupt priority levels */
#define TDL_SIM_IRQ_LEVELS	4

namespace Tdl {

	class Interrupt;

	class Core {
#if TDL_PLATFORM == TDL_PLATFORM_SIM
		friend class Interrupt;
#endif
	public:
		typedef uint32_t irq_state_t;

		/* How many cores the chip has */
		static unsigned int	count();

		/* The calling core. nullptr on a thread that isn't one
		 * (simulator and Linux only)
		 */
		static Core *		current();

		/* Start core num running fn(ctx), and return it once it
		 * runs. nullptr if there is no such core, if it is the
		 * calling one, or if it is already running.
		 */
		static Core *		start_secondary(unsigned int num,
							void (*fn)(void *ctx), void *ctx);

		inline unsigned int	num() const	{ return m_num; }

		/* Mask the calling core's interrupts; returns what to
		 * restore
		 */
		static irq_state_t	mask();
		static void		unmask(irq_state_t state);

		/* Only called by run(), to set up the calling thread as core 0 */
		static void		boot();

	private:
		enum {
			IDLE,		/* not started */
			STARTING,	/* claimed by start_secondary() */
			RUNNING,	/* its code runs */
		};

		Core() : m_num(0), m_state(IDLE) { }
		Core(const Core &) = delete;
		Core & operator = (const Core &) = delete;

		/* The table of all cores, count() entries, defined in the platform's file */
		static Core		s_table[];

		unsigned int		m_num;
		std::atomic<int>	m_state;

#if TDL_PLATFORM == TDL_PLATFORM_SIM
		/* Interrupts, delivered with a signal to the core's thread
		 * (tdl_core_thread.cpp)
		 */
		static void		setup_thread(Core *core);
		static void		run_pending();
		static void		signal_handler(int sig);
		/* Wake up core after something was queued for it */
		static void		kick(Core *core);

		/* Its thread, and what is pending for it, a queue per
		 * priority level
		 */
		pthread_t		m_thread;
		SharedQueue		m_pending[TDL_SIM_IRQ_LEVELS];
#endif
	};

#if TDL_PLATFORM == TDL_PLATFORM_RP2040
	inline Core::irq_state_t Core::mask()
		{ return save_and_disable_interrupts(); }
	inline void Core::unmask(irq_state_t state)
		{ restore_interrupts(state); }
#endif
};

#endif /* _TDL_CORE_H */
