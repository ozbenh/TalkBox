#ifndef _TDL_INTERRUPT_H
#define _TDL_INTERRUPT_H

/*
 * Poor attempt at abstracting interrupt sources...
 *
 * Interrupt is the base class of what can interrupt a core: a GPIO
 * (InterruptGpio, tdl_interrupt_gpio.h), a timer (tdl_timer.h), and so
 * on. Which hardware vector a source uses is the platform's business:
 * nothing here has interrupt numbers.
 *
 * For now, we follow a Pico-style model, an interrupt is delivered to
 * the core that creates it, which is also the one that should configure
 * and enable it.
 *
 * When it fires, in interrupt context on that core, it does one of:
 *
 *  - call the callback set with set_callback() if any (along with
 *    some extra arguments provided). This is a "fast path" which avoids
 *    having to subclass, and makes it easier when one handler is meant
 *    to deal with multiple interrupts.
 *  - otherwise the handler() method is called: subclasses can override it,
 *    or keep the default one, which sends a Tdl event set with set_event(),
 *    its data pointing to the Interrupt.
 *    Beware that a level-triggered source in that mode (that nothing clears)
 *    will fire again and again... so the event mode is only suitable for
 *    edge-triggered interrupts.
 *
 * Handlers/callbacks are called in interrupt context or, in Linux/sim, can
 * be called in a signal handler, so beware.
 *
 * Priorities: levels, 0 the most urgent, levels() of them. Sources that
 * share a hardware vector share its priority.
 *
 * Destroying an interrupt that is still enabled is a programming error:
 * it is disabled first, with a warning.
 */

#include "tdl_common.h"
#include "tdl_core.h"
#include "tdl_async_event.h"
#if TDL_PLATFORM == TDL_PLATFORM_SIM
#include "tdl_shared_queue.h"
#endif

namespace Tdl {
#if TDL_PLATFORM == TDL_PLATFORM_SIM
	namespace Sim {
		class Board;
		class Object;
	};
#endif

	class Interrupt
#if TDL_PLATFORM == TDL_PLATFORM_SIM
			: private SharedQueueNode
#endif
	{
#if TDL_PLATFORM == TDL_PLATFORM_SIM
		friend class Core;
		friend class Sim::Board;
#endif
	public:
		virtual ~Interrupt();

		Interrupt(const Interrupt &) = delete;
		Interrupt & operator = (const Interrupt &) = delete;

		/* Configure callback or event (either, you can't do both) */
		void		set_callback(void (*fn)(void *ctx, int id), void *ctx, int id);
		void		set_event(AsyncEventEmitter *emitter, uint32_t type);

		/* Should be called from the interrupt's own core */
		void		set_priority(unsigned int level);
		void		enable();
		void		disable();

		/* In case you don't know ... */
		inline bool	enabled() const		{ return m_enabled; }
		inline Core *	core() const		{ return m_core; }

		/* Counter of events that couldn't be queued */
		inline unsigned int dropped() const	{ return m_dropped; }

		/* How many priority levels the platform has */
		static unsigned int levels();

		/* This should be protected but right now, the callers are a
		 * bit messy and not friends... will fix. Don't use it !
		 */
		inline void	fire()
		{
			if (m_fn)
				m_fn(m_ctx, m_id);
			else
				handler();
		}

#if TDL_PLATFORM == TDL_PLATFORM_SIM
		/* Simulator interfaces */

		/* raise() is used by the models that act as interrupt
		 * sources (the GPIO watcher, the PIO block, the timers).
		 *
		 * It is what a model calls when its interrupt line would
		 * assert on real hardware. It marks the interrupt pending and
		 * queues it on its core, whose thread then runs the handler
		 * from a signal, or at the next unmask() if the core is masked.
		 * If it's called while the board is evaluating an instant, the
		 * delivery waits until that instant has settled, so the handler
		 * sees the final state of the signals. Raising a disabled
		 * interrupt does nothing, and raising it again before its
		 * handler has run only gives one call to the handler.
		 */
		void		raise();
                  
		/* set_source() is called once by the simulator side of a
		 * subclass, usually from its constructor (InterruptGpio,
		 * InterruptPio), to say which model drives this interrupt.
		 * That model is asked to look at its inputs again when the
		 * interrupt is enabled, so a level that is already active fires
		 * straight away.
		 * With "reevaluate" set, it's also asked after each handler,
		 * so a level-triggered source keeps firing for as long as the
		 * level holds, like the real thing.
		 */
		void		set_source(Sim::Object *source, bool reevaluate);
#endif

	protected:
		Interrupt();

		virtual void	handler();

		/* The platform's side, for each kind of source */
		virtual void	hw_enable(bool on) = 0;
		virtual void	hw_set_priority(unsigned int level) = 0;

		/* For the subclasses' destructors, which must call it: the
		 * base one can no longer reach hw_enable()
		 */
		void		shutdown();

#if TDL_PLATFORM == TDL_PLATFORM_RP2040
		/* Convert a level to the SDK's priority (0 to 255, the top bits) */
		static inline uint8_t nvic_priority(unsigned int level)
			{ return (uint8_t)(level * (256 / levels())); }
#endif

#if TDL_PLATFORM == TDL_PLATFORM_SIM
		/* The interrupt's state, in one atomic word: flags, and what
		 * a subclass keeps with them (a timer's deadline, above
		 * WORD_SHIFT), so that one compare-and-swap decides
		 */
		enum : uint64_t {
			ENABLED		= 1u << 0,
			PENDING		= 1u << 1,
			/* On a list: the board's, or its core's queue */
			QUEUED		= 1u << 2,
			RUNNING		= 1u << 3,
			/* For subclasses: a timer armed */
			ARMED		= 1u << 4,
		};
		static const unsigned int WORD_SHIFT = 5;

		std::atomic<uint64_t> m_word;

		/* From word w to desired, raising it on the way if it is
		 * enabled. false if the word wasn't w any more.
		 */
		bool		trigger(uint64_t w, uint64_t desired);
#endif

	private:
		Core *		m_core;
		void		(*m_fn)(void *ctx, int id);
		void *		m_ctx;
		int		m_id;
		AsyncEventEmitter *m_emitter;
		uint32_t	m_type;
		unsigned int	m_level;
		bool		m_level_set;
		bool		m_enabled;
		volatile unsigned int m_dropped;

#if TDL_PLATFORM == TDL_PLATFORM_SIM
		/* Onto its core's queue, and tell the core */
		void		deliver();

		Sim::Object *	m_source;
		bool		m_reevaluate;
#endif
	};
};

#endif /* _TDL_INTERRUPT_H */
