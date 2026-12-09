/*
 * Timers in the simulator (tdl_timer.h): a board model each, which waits
 * for the deadline with a wake-up, then raises the timer's interrupt,
 * delivered to the core that owns it.
 *
 * The deadline lives in the interrupt's word, with ARMED. start() and
 * cancel() change it with one compare-and-swap and mark the model, so
 * they are safe at interrupt time; the model fires with one too, from the
 * word it read, so a cancel() or a new start() in between makes it fail
 * and look again: the deadline itself tells one arming from another.
 */
#include <cstdio>
#include <cstdlib>

#include "tdl_timer.h"
#include "tdl_sim_board.h"

/* How many timers the simulated chip has */
#ifndef TDL_SIM_TIMERS
#define TDL_SIM_TIMERS	4
#endif

using namespace Tdl;
using namespace Tdl::Sim;

namespace {
	std::atomic<unsigned int> s_timers;
}

struct Tdl::TimerModel : public Model {
	TimerModel(TimerBase *timer)
		: Model(Board::get()), timer(timer), wake(this, 0) { }

	virtual void tick(unsigned int reasons)
	{
		const uint64_t FLAGS = (1ull << TimerBase::WORD_SHIFT) - 1;

		for (;;) {
			uint64_t w = timer->m_word.load(std::memory_order_acquire);

			if (!(w & TimerBase::ARMED)) {
				wake.cancel();
				return;
			}
			uint64_t deadline = w >> TimerBase::WORD_SHIFT;
			uint64_t now = board()->now() / us(1);
			if (now < deadline) {
				wake.at(us(deadline));
				return;
			}

			/* Due: one-shot, disarmed; repeating, on to the next
			 * period (those missed altogether skipped)
			 */
			uint64_t period = timer->m_period.load(std::memory_order_acquire);
			uint64_t desired;
			if (!period) {
				desired = w & ~TimerBase::ARMED;
			} else {
				uint64_t next = deadline;
				do
					next += period;
				while (next <= now);
				desired = (w & FLAGS) | next << TimerBase::WORD_SHIFT;
			}
			if (timer->trigger(w, desired) && !period)
				return;
			/* Repeating: wait for the next; or the word changed:
			 * look again
			 */
		}
	}

	TimerBase *	timer;
	Wakeup		wake;
};

uint64_t Tdl::timer_now_us()
{
	Board *b = Board::get();

	return b ? b->now() / us(1) : 0;
}

Tdl::TimerBase::TimerBase()
	: m_model(nullptr), m_period(0)
{
	TDL_ASSERT(Board::get());
	if (++s_timers > TDL_SIM_TIMERS) {
		fprintf(stderr, "[sim] no timer left (the chip has %u)\n", TDL_SIM_TIMERS);
		abort();
	}
	m_model = new TimerModel(this);
	enable();
}

Tdl::TimerBase::~TimerBase()
{
	shutdown();
	delete m_model;
	s_timers--;
}

void Tdl::TimerBase::hw_enable(bool on)
{
}

void Tdl::TimerBase::hw_set_priority(unsigned int level)
{
}

void Tdl::TimerBase::sim_start(uint64_t deadline_us, uint64_t period_us)
{
	const uint64_t KEEP = ENABLED | QUEUED | RUNNING;
	uint64_t w = m_word.load(std::memory_order_relaxed);

	m_period.store(period_us, std::memory_order_release);
	/* Armed for the new deadline; one pending from before is dropped */
	while (!m_word.compare_exchange_weak(w, (w & KEEP) | ARMED |
					     deadline_us << WORD_SHIFT,
					     std::memory_order_acq_rel,
					     std::memory_order_relaxed))
		;
	m_model->mark();
}

void Tdl::TimerBase::sim_cancel()
{
	const uint64_t KEEP = ENABLED | QUEUED | RUNNING;
	uint64_t w = m_word.load(std::memory_order_relaxed);

	while (!m_word.compare_exchange_weak(w, w & KEEP, std::memory_order_acq_rel,
					     std::memory_order_relaxed))
		;
}

bool Tdl::TimerBase::sim_armed() const
{
	return m_word.load(std::memory_order_acquire) & ARMED;
}

Tdl::OneShotTimer::OneShotTimer()
{
}

Tdl::OneShotTimer::~OneShotTimer()
{
	cancel();
	disable();
}

void Tdl::OneShotTimer::start(uint64_t deadline_us)
{
	sim_start(deadline_us, 0);
}

void Tdl::OneShotTimer::cancel()
{
	sim_cancel();
}

bool Tdl::OneShotTimer::armed() const
{
	return sim_armed();
}

Tdl::RepeatingTimer::RepeatingTimer()
{
}

Tdl::RepeatingTimer::~RepeatingTimer()
{
	cancel();
	disable();
}

void Tdl::RepeatingTimer::start(uint64_t period_us)
{
	TDL_ASSERT(period_us);
	sim_start(timer_now_us() + period_us, period_us);
}

void Tdl::RepeatingTimer::cancel()
{
	sim_cancel();
}

bool Tdl::RepeatingTimer::armed() const
{
	return sim_armed();
}
