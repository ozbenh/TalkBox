/*
 * The cores, in the simulator and on Linux: threads (tdl_core.h)
 *
 * In the simulator, interrupts (tdl_interrupt.h) are delivered to a core
 * with a signal (SIGUSR1) to its thread, so that its code is stopped
 * while the handler runs, as on a chip. Masking is done here, with no
 * system call: mask() raises a per-thread depth; a signal arriving while
 * it isn't 0 only notes that something is deferred, and the unmask()
 * that brings it back to 0 runs what is pending. While handlers run, the
 * depth is raised too: no handler interrupts another on the same core.
 * A thread never signals itself: what it queues for its own core runs at
 * its next unmask(), or at once if it isn't masked.
 *
 * What is pending for a core waits on one queue per priority level, the
 * most urgent drained first. In a level, the order is the order of
 * arrival, which isn't deterministic across threads: use levels for that.
 */
#include <cerrno>
#include <thread>

#include "tdl_core.h"

#if TDL_PLATFORM == TDL_PLATFORM_SIM
#include <csignal>

#include "tdl_interrupt.h"
#include "tdl_sim_board.h"
#endif

/* How many cores there are */
#ifndef TDL_THREAD_CORES
#define TDL_THREAD_CORES	2
#endif

using namespace Tdl;

Core Tdl::Core::s_table[TDL_THREAD_CORES];

namespace {
	/* The core this thread stands for; nullptr on threads TDL didn't
	 * start
	 */
	thread_local Core *		s_current;

	/* How deep the calling thread masks, read by the signal handler,
	 * and whether something waits for the unmask
	 */
	thread_local int		s_depth;
	thread_local std::atomic<int>	s_deferred;
}

unsigned int Tdl::Core::count()
{
	return TDL_THREAD_CORES;
}

Core *Tdl::Core::current()
{
	return s_current;
}

#if TDL_PLATFORM == TDL_PLATFORM_SIM
/* Set up the calling thread as core: everything a signal handler reads
 * is touched here first, so that it is never allocated in the handler
 */
void Tdl::Core::setup_thread(Core *core)
{
	s_current = core;
	s_depth = 0;
	s_deferred.store(0, std::memory_order_relaxed);
	core->m_thread = pthread_self();
}

void Tdl::Core::signal_handler(int sig)
{
	int saved = errno;

	if (s_current) {
		if (s_depth)
			s_deferred.store(1, std::memory_order_relaxed);
		else
			run_pending();
	}
	errno = saved;
}

/* On the core's own thread, unmasked (in a signal, or in unmask()) */
void Tdl::Core::run_pending()
{
	Core *c = s_current;

	if (!c)
		return;
	do {
		s_depth = s_depth + 1;
		std::atomic_signal_fence(std::memory_order_seq_cst);
		for (;;) {
			Interrupt *irq = nullptr;

			/* The most urgent first, again after each handler */
			for (unsigned int l = 0; l < TDL_SIM_IRQ_LEVELS && !irq; l++) {
				SharedQueueNode *n = c->m_pending[l].pop();
				if (n)
					irq = static_cast<Interrupt *>(n);
			}
			/* Nothing, or a producer half way: its signal will
			 * come once it is done
			 */
			if (!irq)
				break;

			/* Off the queue: running, and pending taken */
			uint64_t w = irq->m_word.load(std::memory_order_relaxed), nw;
			do
				nw = (w & ~(Interrupt::QUEUED | Interrupt::PENDING)) |
				     Interrupt::RUNNING;
			while (!irq->m_word.compare_exchange_weak(w, nw, std::memory_order_acq_rel,
								  std::memory_order_relaxed));
			if (w & Interrupt::PENDING) {
				irq->fire();
				/* A level source looks again (before running
				 * drops: then the object may be gone)
				 */
				if (irq->m_reevaluate && irq->m_source)
					irq->m_source->mark(Sim::Object::REASON_EXTERNAL);
			}
			irq->m_word.fetch_and(~Interrupt::RUNNING, std::memory_order_release);
		}
		std::atomic_signal_fence(std::memory_order_seq_cst);
		s_depth = s_depth - 1;
		std::atomic_signal_fence(std::memory_order_seq_cst);
	} while (s_deferred.exchange(0, std::memory_order_acq_rel));
}

void Tdl::Core::kick(Core *core)
{
	if (core == s_current) {
		if (s_depth)
			s_deferred.store(1, std::memory_order_relaxed);
		else
			run_pending();
		return;
	}
	if (core->m_state.load(std::memory_order_acquire) == RUNNING)
		pthread_kill(core->m_thread, SIGUSR1);
}

#endif

void Tdl::Core::boot()
{
	Core *c = &s_table[0];

	c->m_num = 0;
#if TDL_PLATFORM == TDL_PLATFORM_SIM
	setup_thread(c);

	struct sigaction sa;
	sa.sa_handler = signal_handler;
	sigemptyset(&sa.sa_mask);
	/* Not SA_NODEFER: the signal is blocked while its handler runs */
	sa.sa_flags = SA_RESTART;
	sigaction(SIGUSR1, &sa, nullptr);
#else
	s_current = c;
	s_depth = 0;
#endif
	c->m_state.store(RUNNING, std::memory_order_release);
}

Core *Tdl::Core::start_secondary(unsigned int num, void (*fn)(void *ctx), void *ctx)
{
	if (num >= TDL_THREAD_CORES || (s_current && s_current->m_num == num))
		return nullptr;
	Core *c = &s_table[num];
	int idle = IDLE;
	if (!c->m_state.compare_exchange_strong(idle, STARTING))
		return nullptr;

	c->m_num = num;
	/* The thread sets itself up first, then runs fn. It is detached:
	 * if fn never returns, it is dropped when the process exits.
	 */
	std::thread([c, fn, ctx]() {
#if TDL_PLATFORM == TDL_PLATFORM_SIM
		setup_thread(c);
#else
		s_current = c;
		s_depth = 0;
#endif
		c->m_state.store(RUNNING, std::memory_order_release);
		fn(ctx);
	}).detach();
	while (c->m_state.load(std::memory_order_acquire) != RUNNING)
		std::this_thread::yield();
	return c;
}

Core::irq_state_t Tdl::Core::mask()
{
	irq_state_t s = s_depth;

	s_depth = s + 1;
	std::atomic_signal_fence(std::memory_order_seq_cst);
	return s;
}

void Tdl::Core::unmask(irq_state_t state)
{
	std::atomic_signal_fence(std::memory_order_seq_cst);
	s_depth = state;
	std::atomic_signal_fence(std::memory_order_seq_cst);
#if TDL_PLATFORM == TDL_PLATFORM_SIM
	/* A signal landing just before this runs them itself */
	if (!state && s_deferred.exchange(0, std::memory_order_acq_rel))
		run_pending();
#endif
}

#if TDL_PLATFORM == TDL_PLATFORM_LINUX
int Tdl::run(int (*app_main)(int, char **), int argc, char **argv)
{
	Core::boot();
	return app_main(argc, argv);
}
#endif
