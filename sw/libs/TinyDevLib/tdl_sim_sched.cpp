/*
 * Simulated time: the timers, the pass that runs them, and the simulator
 * lock (tdl_sim_sched.h)
 */
#include <condition_variable>
#include <mutex>

#include "tdl_sim_sched.h"

using namespace Tdl;
using namespace Tdl::Sim;

/* Longest wait for the wall clock in one poll() */
#define SIM_MAX_WAIT_US		1000

namespace {
	/* Recursive: a model entered under the lock may call code that
	 * takes it too (an interrupt handler run by a timer calling
	 * Tdl::Pio, say)
	 */
	std::recursive_mutex s_lock;

	/* The clock scheduler */
	std::atomic<Scheduler *> s_clock;
}

Tdl::Sim::Lock::Lock()
{
	s_lock.lock();
}

Tdl::Sim::Lock::~Lock()
{
	s_lock.unlock();
}

void Tdl::Sim::Timer::start(time_ps_t at, Phase phase)
{
	TDL_ASSERT(at >= m_sched->m_now);
	cancel();
	m_at = at;
	m_phase = phase;
	m_seq = m_sched->m_seq++;
	m_sched->m_timers.add_tail(this);
}

void Tdl::Sim::Timer::start_in(time_ps_t delay, Phase phase)
{
	start(m_sched->m_now + delay, phase);
}

Tdl::Sim::Scheduler::Scheduler(Pace pace)
	: m_pace(pace), m_hook(nullptr), m_now(0), m_seq(0), m_wall_start_us(0),
	  m_started(false)
{
	Scheduler *none = nullptr;

	s_clock.compare_exchange_strong(none, this);
}

Tdl::Sim::Scheduler::~Scheduler()
{
	Scheduler *me = this;

	s_clock.compare_exchange_strong(me, nullptr);
}

void Tdl::Sim::Scheduler::set_clock()
{
	s_clock = this;
}

Timer *Tdl::Sim::Scheduler::earliest()
{
	Timer *best = nullptr;

	/* By time, then phase, then start order */
	for (Timer &t : m_timers) {
		if (!best || t.m_at < best->m_at ||
		    (t.m_at == best->m_at &&
		     (t.m_phase < best->m_phase ||
		      (t.m_phase == best->m_phase && t.m_seq < best->m_seq))))
			best = &t;
	}
	return best;
}

/* Run t, then the others due at the same time. With the lock held */
void Tdl::Sim::Scheduler::run(Timer *t)
{
	if (!t)
		return;

	time_ps_t at = t->m_at;
	m_now = at;
	do {
		t->cancel();
		t->m_client->expired(t);
		t = earliest();
	} while (t && t->m_at == at);
	if (m_hook)
		m_hook->settle();
}

time_ps_t Tdl::Sim::Scheduler::wall_now(uint64_t now_us)
{
	if (!m_started) {
		m_wall_start_us = now_us - m_now / us(1);
		m_started = true;
	}
	return us(now_us - m_wall_start_us);
}

void Tdl::Sim::Scheduler::catch_up()
{
	if (m_pace != PACE_REALTIME)
		return;

	Timer *t = earliest();
	time_ps_t wall = wall_now(wall_time_us());
	if (wall > m_now && (!t || wall < t->m_at))
		m_now = wall;
}

void Tdl::Sim::Scheduler::poll()
{
	/* Paced in real time: how long to wait for the wall clock, which
	 * happens without the lock, and whether a timer is due then
	 */
	uint64_t wait_us;
	bool due;

	m_thread = std::this_thread::get_id();
	{
		Lock l;
		Timer *t = earliest();

		if (m_pace == PACE_FAST) {
			run(t);
			return;
		}

		uint64_t now_us = wall_time_us();

		/* Until the next timer, simulated time is the wall clock's */
		time_ps_t wall = wall_now(now_us);
		if (wall > m_now && (!t || wall < t->m_at))
			m_now = wall;
		if (!t) {
			/* Nothing to run: let a little time pass rather
			 * than spin
			 */
			wait_us = SIM_MAX_WAIT_US;
			due = false;
		} else {
			uint64_t due_us = m_wall_start_us + t->m_at / us(1);
			if (due_us <= now_us) {
				run(t);
				return;
			}
			/* Too far: the timer waits for a later poll(), so
			 * that the loop's other pollers still run
			 */
			wait_us = due_us - now_us;
			due = wait_us <= SIM_MAX_WAIT_US;
			if (!due)
				wait_us = SIM_MAX_WAIT_US;
		}
	}
	wall_sleep_us(wait_us);
	if (!due)
		return;

	/* The earliest timer is due now: the same one, or one started for
	 * earlier meanwhile
	 */
	Lock l;
	run(earliest());
}

Scheduler *Tdl::Sim::clock()
{
	return s_clock;
}

time_ps_t Tdl::Sim::clock_now()
{
	Scheduler *c = s_clock;

	return c ? c->now() : 0;
}

uint64_t Tdl::Sim::clock_us()
{
	return clock_now() / us(1);
}

namespace {
	/* A sleeper's timer: tells it when it runs */
	struct Wake : public Timer::Client {
		virtual void expired(Timer *t)
		{
			std::lock_guard<std::mutex> l(lock);
			done = true;
			woken.notify_all();
		}

		std::mutex		lock;
		std::condition_variable	woken;
		bool			done = false;
	};
}

void Tdl::Sim::clock_sleep_us(uint64_t delay)
{
	Scheduler *c = s_clock;

	TDL_ASSERT(c);
	if (!c)
		return;
	/* Its own thread would wait for itself */
	TDL_ASSERT(c->m_thread.load() != std::this_thread::get_id());

	Wake w;
	Timer t(c, &w);
	{
		Lock l;
		t.start_in(us(delay));
	}
	std::unique_lock<std::mutex> l(w.lock);
	w.woken.wait(l, [&w] { return w.done; });
}
