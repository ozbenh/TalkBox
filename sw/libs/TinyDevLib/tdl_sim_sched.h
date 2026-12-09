#ifndef _TDL_SIM_SCHED_H
#define _TDL_SIM_SCHED_H

/*
 * Simulated time, for TDL_PLATFORM_SIM: a virtual clock, and timers that
 * models of the hardware around the program (or of the chip's own
 * blocks) use to act at given instants.
 *
 * Time is a count of picoseconds from the Scheduler's creation. Nothing
 * in the scheduler reads the wall clock but to pace itself, so a run is
 * the same every time.
 *
 * Models own their timers (Timer), so nothing is allocated. A timer
 * calls its client's expired() when its time comes.
 *
 * The Scheduler is a TDL Poller, attached to the poll loop of the thread
 * that runs the simulation. Each poll() runs the earliest timer, then the
 * others due at the same time, including those started for that time by
 * the ones it ran.
 *
 * At one instant, as in an HDL simulator, what drives runs before what
 * samples: timers in the DRIVE phase (the default) first, then those in
 * the READ phase, which so see a signal as it is at that instant. A READ
 * timer that starts a DRIVE timer for the same instant has it run before
 * the remaining READ ones. Within a phase, oldest start first. Before
 * both, the EDGE phase: the board's clock edges (tdl_sim_board.h), so
 * that clocked objects see the state from before anything else at that
 * instant.
 *
 * Paced in real time, the scheduler first waits for the wall clock to
 * reach that time, a millisecond at most per poll() so that the loop's
 * other pollers still run, and simulated time follows the wall clock
 * while nothing is due. Fast, it runs it straight away. Fast is for a
 * single simulated time: tests, or one thread running all of the
 * simulation.
 *
 * The simulated clock: the time of one scheduler, the clock scheduler,
 * which is the first one created unless set_clock() picks another. It is
 * for code that knows it runs in the simulator (clock_us(), and the
 * others below), and is TDL's default clock (TimeStamp, sleep_ms()...)
 * when built with TDL_SIM_SIMULATED_TIME (tdl_platform_sim.h). Sleeping
 * on it starts a timer and waits for it to run: the thread that polls
 * the clock scheduler must not, it would wait forever.
 *
 * The simulator lock (Lock) protects the simulation's state: the
 * scheduler and its timers, and whatever the models keep. poll() holds
 * it while it runs timers, so expired() is called with it held. Code
 * that enters a model from elsewhere (another thread, or its own thread
 * outside poll()) takes it with a Lock. It is recursive, so taking it
 * again under itself is fine. Never block or sleep while holding it.
 */

#include <atomic>
#include <cstdint>
#include <thread>

#include "tdl_common.h"
#include "tdl_list.h"
#include "tdl_poll.h"

namespace Tdl {
	namespace Sim {

		/* Simulated time, in picoseconds */
		typedef uint64_t time_ps_t;

		static inline constexpr time_ps_t ns(uint64_t ns) { return ns * 1000u; }
		static inline constexpr time_ps_t us(uint64_t us) { return us * 1000000u; }
		static inline constexpr time_ps_t ms(uint64_t ms) { return ms * 1000000000u; }

		class Scheduler;

		/* The simulator lock, held while it is in scope */
		class Lock {
		public:
			Lock();
			~Lock();

			Lock(const Lock &) = delete;
			Lock & operator = (const Lock &) = delete;
		};

		class Timer : private ListNode<Timer> {
			friend class List<Timer>;
			friend class Scheduler;

		public:
			/* Who gets told. A model with several timers tells
			 * them apart by the timer it is given.
			 */
			class Client {
			public:
				virtual void	expired(Timer *timer) = 0;
			protected:
				~Client() { }
			};

			enum Phase {
				EDGE,		/* a clock edge, before all */
				DRIVE,		/* changes what others see */
				READ,		/* samples it, after the changes */
			};

			Timer(Scheduler *sched, Client *client)
				: m_sched(sched), m_client(client), m_at(0),
				  m_phase(DRIVE), m_seq(0) { }

			/* Expire at time at, not before now. A running timer
			 * is moved.
			 */
			void		start(time_ps_t at, Phase phase = DRIVE);

			/* Expire delay from now */
			void		start_in(time_ps_t delay, Phase phase = DRIVE);

			/* Stop it if it is running */
			inline void	cancel()	{ unlink(); }

			inline bool	running() const	{ return linked(); }

			/* When it expires, or expired last */
			inline time_ps_t when() const	{ return m_at; }

		private:
			Scheduler *	m_sched;
			Client *	m_client;
			time_ps_t	m_at;
			Phase		m_phase;
			/* Start order, for timers due at the same time */
			uint64_t	m_seq;
		};

		void		clock_sleep_us(uint64_t us);

		class Scheduler : public Poller {
			friend class Timer;
			friend void clock_sleep_us(uint64_t us);

		public:
			enum Pace {
				PACE_REALTIME,	/* follows the wall clock */
				PACE_FAST,	/* as fast as it goes */
			};

			/* Told after the timers due at an instant have run,
			 * with the lock still held: the board (tdl_sim_board.h)
			 */
			class Hook {
			public:
				virtual void	settle() = 0;
			protected:
				~Hook() { }
			};

			Scheduler(Pace pace);
			~Scheduler();

			inline Pace	pace() const	{ return m_pace; }

			void		set_hook(Hook *hook)	{ m_hook = hook; }

			/* Paced in real time, and with the lock held: bring
			 * simulated time up to the wall clock, as poll() does
			 * while nothing is due
			 */
			void		catch_up();

			/* Can be read from any thread */
			inline time_ps_t now() const	{ return m_now; }

			/* Make it the clock scheduler */
			void		set_clock();

			/* Any timer running ? */
			inline bool	pending()	{ return !m_timers.empty(); }

			virtual void	poll();

		private:
			Timer *		earliest();
			void		run(Timer *t);
			/* The wall clock as simulated time */
			time_ps_t	wall_now(uint64_t now_us);

			Pace		m_pace;
			Hook *		m_hook;
			std::atomic<time_ps_t> m_now;
			/* The thread that polls it */
			std::atomic<std::thread::id> m_thread;
			/* The running timers, in no order: there are few */
			List<Timer>	m_timers;
			uint64_t	m_seq;
			/* Real time pacing: the wall clock, in us, at
			 * simulated time 0
			 */
			uint64_t	m_wall_start_us;
			bool		m_started;
		};

		/*
		 * The simulated clock, from any thread. With no clock
		 * scheduler, its time is 0, and sleeping on it is a bug.
		 */
		Scheduler *	clock();
		time_ps_t	clock_now();
		uint64_t	clock_us();
		void		clock_sleep_us(uint64_t us);
	};
};

#endif /* _TDL_SIM_SCHED_H */
