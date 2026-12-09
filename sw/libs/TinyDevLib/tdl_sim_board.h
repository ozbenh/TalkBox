#ifndef _TDL_SIM_BOARD_H
#define _TDL_SIM_BOARD_H

/*
 * The simulated board, for TDL_PLATFORM_SIM: everything that isn't a core.
 * On-chip blocks and external devices are behavioural models and clocked
 * objects, connected by nets.
 *
 * Nets and pins. A net is a wire; a pin is one driver or reader on it. A
 * pin's state is driven high or low, released (hi-Z), or pulled high or
 * low; a pull-up resistor is just a pin that pulls, with nothing behind
 * it. A net's level is high, low or undefined: any drive wins, opposite
 * drives are a conflict; else any pull; else it floats. Conflicts are
 * logged, on the settled state of an instant, and so are floating nets
 * that a model watches. Reading an undefined net as a bool gives
 * UNDEFINED_READ (0).
 *
 * Objects (Object): what pins and wake-ups mark for attention. Two kinds:
 *
 *  - Models, behavioural: tick(reasons) when one of their watched nets
 *    changed (REASON_PIN), when a wake-up they asked for is due
 *    (reason_wakeup(id)), or when another thread handed them something
 *    and marked them (REASON_EXTERNAL). Possibly several times in one
 *    instant, possibly with reasons 0 (then just return).
 *  - Clocked objects: clock(edge) on the edges of their clock (Clk),
 *    before anything else at that instant: they see the nets as the
 *    previous instants left them, and what they write is resolved with
 *    the rest of the instant, as with flip-flops. A countdown
 *    says when the next clock() is (set_countdown()); 0 stops them, and a
 *    change on a net they watch puts them back on the next edge of their
 *    own grid strictly after now. A change landing exactly on an edge may
 *    be seen one edge late, as with metastability on a real chip.
 *
 * An instant: at a simulated time where something is due, the clock edges
 * first, then the timers and wake-ups due, then the board runs passes
 * (delta cycles) until nothing changes: resolve the nets written since
 * the last pass, mark the objects watching those that changed, then tick
 * them. A zero-delay loop that doesn't settle is cut short and logged.
 *
 * Threads. The board's state is single-threaded: only the board resolves
 * nets and runs objects, either on a thread of its own (start_thread()) or
 * polled from a core's poll loop (attach it there: it is a Poller). Other
 * threads (cores, the window) only write pins, read nets and mark
 * objects, through atomics. Creating and destroying objects, nets and pins
 * takes the simulator lock (Sim::Lock), which the board holds while it runs
 * an instant: never from a tick, nor at interrupt time.
 *
 * Model writers: models create what they need when they are set up; a
 * tick never creates or destroys. A model's API called from a core
 * (firmware-facing) only sets state that is safe to share (atomics,
 * lock-free FIFOs) and marks the model; the model acts on it in tick().
 */

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

#include "tdl_common.h"
#include "tdl_poll.h"
#include "tdl_sim_sched.h"

namespace Tdl {
	class Interrupt;

	namespace Sim {

		class Board;
		class Net;
		class Object;
		struct SimPin;
		struct GpioBank;

		/* The chip's GPIOs (tdl_gpio_sim.cpp), with the board */
		GpioBank *	gpio_bank_create(Board *board);
		void		gpio_bank_destroy(GpioBank *bank);

		/* What a bool read of an undefined net gives */
		static const bool UNDEFINED_READ = false;

		class Net {
			friend class Board;
			friend class Pin;

		public:
			enum Level {
				LOW,
				HIGH,
				UNDEFINED,
			};

			Net(Board *board, const char *name);
			~Net();

			Net(const Net &) = delete;
			Net & operator = (const Net &) = delete;

			inline const char *name() const	{ return m_name; }
			inline Board *	board() const	{ return m_board; }

			/* As the board last resolved it: for models */
			inline Level	level() const
				{ return (Level)m_level.load(std::memory_order_acquire); }

			/* Worked out from the pins now, from any thread,
			 * without storing anything: for cores. An undefined
			 * result gives the board's last level instead.
			 */
			Level		peek() const;

			/* peek() as a bool */
			bool		get() const;

		private:
			Level		compute(bool *conflict) const;

			Board *		m_board;
			const char *	m_name;
			/* Its pins, newest first, never unlinked */
			std::atomic<SimPin *> m_pins;
			std::atomic<int> m_level;
			/* Written from another thread since the last pass */
			std::atomic<bool> m_ext_dirty;
			/* The board's side */
			bool		m_listed;
			Net *		m_next_dirty;
			bool		m_touched;
			Net *		m_next_touched;
			bool		m_conflict;
			bool		m_logged;
			Net *		m_next_all;
		};

		/* A pin on a net. Destroying it releases it; what the net
		 * knows of it stays, dead, until the board is destroyed
		 * (which must outlive its nets, pins and objects).
		 */
		class Pin {
		public:
			enum State {
				HIZ,
				DRIVE_LOW,
				DRIVE_HIGH,
				PULL_LOW,
				PULL_HIGH,
			};

			/* watcher: the object to wake when the net changes,
			 * nullptr for none. passive: it watches but doesn't
			 * read the net as such (a chip's input stage): a net
			 * it alone watches isn't logged when it floats.
			 */
			Pin(Net *net, const char *name, State state = HIZ,
			    Object *watcher = nullptr, bool passive = false);
			~Pin();

			Pin(const Pin &) = delete;
			Pin & operator = (const Pin &) = delete;

			/* From any thread */
			void		set(State state);
			State		state() const;

			inline Net *	net() const	{ return m_net; }

			/* The net's level, for models */
			inline Net::Level level() const	{ return m_net->level(); }
			inline bool	high() const	{ return level() == Net::HIGH; }

		private:
			Net *		m_net;
			SimPin *	m_pin;
		};

		class Object {
			friend class Board;
			friend class Clk;

		public:
			enum {
				REASON_PIN		= 1u << 0,
				REASON_EXTERNAL		= 1u << 1,
			};
			/* Wake-up ids: 0 to 29 */
			static inline unsigned int reason_wakeup(unsigned int id)
				{ return 1u << (2 + id); }

			virtual ~Object();

			Object(const Object &) = delete;
			Object & operator = (const Object &) = delete;

			inline Board *	board() const	{ return m_board; }

			/* From any thread */
			void		mark(unsigned int reasons = REASON_EXTERNAL);

		protected:
			Object(Board *board);

			virtual void	tick(unsigned int reasons) = 0;

		private:
			Board *		m_board;
			/* The board's side */
			unsigned int	m_reasons;
			bool		m_listed;
			Object *	m_next_marked;
			Object *	m_next_all;
			/* Other threads' side */
			std::atomic<unsigned int> m_ext_reasons;
			std::atomic<bool> m_ext_dirty;
		};

		/* A behavioural model */
		class Model : public Object {
		protected:
			Model(Board *board) : Object(board) { }
		};

		/* A model's wake-up: at a time, after a delay, or every
		 * period of a frequency, aligned on time 0. From the
		 * board's thread, or any thread.
		 */
		class Wakeup : private Timer::Client {
		public:
			Wakeup(Object *obj, unsigned int id);
			~Wakeup();

			void		at(time_ps_t t);
			void		after(time_ps_t delay);
			void		every(uint64_t hz);
			void		cancel();

		private:
			virtual void	expired(Timer *timer);

			Timer		m_timer;
			Object *	m_obj;
			unsigned int	m_id;
			uint64_t	m_hz;
			uint64_t	m_n;
		};

		class Clocked;

		/* A clock: edges at n / hz seconds, n from 0 */
		class Clk : private Timer::Client {
			friend class Clocked;
			friend class Board;

		public:
			Clk(Board *board, uint64_t hz);
			~Clk();

			inline uint64_t	hz() const	{ return m_hz; }

			/* When edge n is (rounded up to the picosecond) */
			time_ps_t	edge_time(uint64_t n) const;
			/* The first edge strictly after t */
			uint64_t	edge_after(time_ps_t t) const;

		private:
			virtual void	expired(Timer *timer);
			void		reschedule();

			Board *		m_board;
			uint64_t	m_hz;
			Timer		m_timer;
			/* The edge m_timer is set for */
			uint64_t	m_armed;
			/* expired() is clocking the objects, and reschedules once at the end */
			bool		m_in_edge;
			std::vector<Clocked *> m_objs;
		};

		class Clocked : public Object {
			friend class Clk;
			friend class Board;

		public:
			~Clocked();

			inline Clk *	clk() const	{ return m_clk; }

			/* On the clock: a clock() to come */
			inline bool	scheduled() const	{ return m_next != NONE; }

		protected:
			Clocked(Clk *clk);

			virtual void	clock(uint64_t edge) = 0;

			/* Marked (a net it watches changed, or another
			 * thread): back on the clock, at the next edge of its
			 * grid
			 */
			virtual void	tick(unsigned int reasons);

			/* The next clock() edges from the last one (or from
			 * now, outside clock()); 0 stops it
			 */
			void		set_countdown(unsigned int edges);

			/* The next clock() at that edge, not before now (one
			 * whose time is now runs at this time, as long as its
			 * edge hasn't been run yet)
			 */
			void		schedule_at(uint64_t edge);

		private:
			Clk *		m_clk;
			/* The next edge it is clocked at, NONE for none, and
			 * the last one (the one it is clocked at, when due)
			 */
			uint64_t	m_next;
			uint64_t	m_last;
			unsigned int	m_div;
			bool		m_in_clock;

			static const uint64_t NONE = ~0ull;
		};

		class Board : public Poller, private Scheduler::Hook {
			friend class Tdl::Interrupt;
			friend class Net;
			friend class Pin;
			friend class Object;
			friend class Clk;
			friend class Clocked;

		public:
			/* There is one board: a second can't be created
			 * while it exists
			 */
			Board(Scheduler::Pace pace);
			~Board();

			Board(const Board &) = delete;
			Board & operator = (const Board &) = delete;

			/* The board, nullptr until it is created */
			static Board *	get();

			/* The chip's GPIOs (tdl_gpio_sim.h) */
			inline GpioBank *gpios()	{ return m_gpios; }

			inline Scheduler *scheduler()	{ return &m_sched; }
			inline time_ps_t now() const	{ return m_sched.now(); }

			/* Polled from a core's poll loop (shared thread) */
			virtual void	poll();

			/* Or on a thread of its own, until stop() */
			void		start_thread();
			void		stop();

			/* Is the calling thread running this board's instant
			 * loop (the fast path)?
			 */
			bool		inside() const;

			/* For tests and logs */
			inline unsigned int conflicts() const	{ return m_conflicts; }
			inline unsigned int undefined() const	{ return m_undefined; }
			inline unsigned int unsettled() const	{ return m_unsettled; }
			inline uint64_t	instants() const	{ return m_instants; }

		private:
			virtual void	settle();
			void		instant();
			void		dirty_net(Net *net);
			void		mark_object(Object *obj, unsigned int reasons);
			void		external();
			void		log_nets();

			Scheduler	m_sched;
			/* Something was marked from another thread */
			std::atomic<bool> m_ext;
			/* Everything, for the external scan (structure:
			 * Sim::Lock)
			 */
			Net *		m_nets;
			Object *	m_objects;
			/* Every pin's SimPin, freed with the board */
			SimPin *	m_pins;
			GpioBank *	m_gpios;
			/* The instant's lists */
			Net *		m_dirty;
			Net *		m_touched;
			Object *	m_marked;
			/* Interrupts raised during the instant, delivered once
			 * it settled and the lock is released
			 */
			std::vector<Interrupt *> m_deliver;
			/* The dedicated thread */
			std::thread	m_thread;
			std::atomic<bool> m_stop;
			unsigned int	m_conflicts;
			unsigned int	m_undefined;
			unsigned int	m_unsettled;
			uint64_t	m_instants;
		};
	};
};

#endif /* _TDL_SIM_BOARD_H */
