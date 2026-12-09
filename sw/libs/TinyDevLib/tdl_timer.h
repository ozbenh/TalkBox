#ifndef _TDL_TIMER_H
#define _TDL_TIMER_H

/*
 * Timers: Objects that fire interrupts (tdl_interrupt.h)
 *
 * These are long lived objects, subclasses of Interrupt (so you can
 * use the callback or event interface). They are created on the
 * core where they are expected to fire.
 *
 * You typically use one of the two subclasses:
 *
 *  - OneShotTimer: Fires once after being triggered. start(deadline)
 *    arms it, then it fires. A new start() is needed to re-arm it.
 *    It can be armed from its own handler. A deadline already past
 *    fires at once.
 *  - RepeatingTimer: fires every period after start()'ed and until
 *    cancel()'ed.
 *
 * start() and cancel() may be called at interrupt time. From the
 * timer's own core, nothing fires once cancel() has returned.
 *
 * Times are in microseconds, the current time can be retrieved
 * by timer_now_us(). It is typically the chip's timer. On the Pico,
 * time_us_64() and in the simulator, the simulated time of the board,
 * whatever TDL's default clock is.
 *
 * On the Pico, each takes one of the timer's hardware alarms (4 on the
 * RP2040, one of which the SDK's pico_time uses). Not on Linux.
 */

#include "tdl_common.h"
#include "tdl_interrupt.h"

#if TDL_PLATFORM == TDL_PLATFORM_SIM
#include <atomic>
#endif

#if TDL_PLATFORM == TDL_PLATFORM_RP2040 || TDL_PLATFORM == TDL_PLATFORM_SIM
namespace Tdl {

	uint64_t	timer_now_us();

#if TDL_PLATFORM == TDL_PLATFORM_RP2040
	/* The platform's alarm callback */
	struct TimerIrq;
#else
	/* The board model behind a timer */
	struct TimerModel;
#endif

	/* Common base class of both timers, with the platform-specific code */
	class TimerBase : public Interrupt {
	public:
		virtual ~TimerBase();

	protected:
		TimerBase();

		virtual void	hw_enable(bool on);
		virtual void	hw_set_priority(unsigned int level);

#if TDL_PLATFORM == TDL_PLATFORM_RP2040
		/* Arm the hardware for at; it may have passed */
		void		arm(uint64_t at);
		void		disarm();

		/* The hardware's time came (or a stale interrupt) */
		virtual void	due() = 0;

	private:
		friend struct TimerIrq;
		unsigned int	m_alarm;
#elif TDL_PLATFORM == TDL_PLATFORM_SIM
		/*
		 * The deadline is in the interrupt's word, with ARMED: a
		 * start() or a cancel() is one compare-and-swap, safe at
		 * interrupt time, and the board model that waits for the
		 * deadline fires with one too, which fails if either came
		 * in between.
		 */
		void		sim_start(uint64_t deadline_us, uint64_t period_us);
		void		sim_cancel();
		bool		sim_armed() const;

	private:
		friend struct TimerModel;
		struct TimerModel *m_model;
		/* 0 for a one-shot */
		std::atomic<uint64_t> m_period;
#endif
	};

	class OneShotTimer : public TimerBase {
	public:
		OneShotTimer();
		~OneShotTimer();

		void		start(uint64_t deadline_us);
		void		cancel();

		bool		armed() const;

#if TDL_PLATFORM == TDL_PLATFORM_RP2040
	protected:
		virtual void	due();

	private:
		uint64_t	m_deadline;
		volatile bool	m_armed;
#endif
	};

	class RepeatingTimer : public TimerBase {
	public:
		RepeatingTimer();
		~RepeatingTimer();

		void		start(uint64_t period_us);
		void		cancel();

		bool		armed() const;

#if TDL_PLATFORM == TDL_PLATFORM_RP2040
	protected:
		virtual void	due();

	private:
		uint64_t	m_period;
		uint64_t	m_next;
		volatile bool	m_armed;
#endif
	};
};
#endif

#endif /* _TDL_TIMER_H */
