/*
 * Interrupt sources (tdl_interrupt.h)
 */
#include <cstdio>
#include <thread>

#include "tdl_interrupt.h"
#if TDL_PLATFORM == TDL_PLATFORM_SIM
#include "tdl_sim_board.h"
#endif

using namespace Tdl;

Tdl::Interrupt::Interrupt()
	: m_core(Core::current()), m_fn(nullptr), m_ctx(nullptr), m_id(0),
	  m_emitter(nullptr), m_type(0), m_level(levels() / 2), m_level_set(false),
	  m_enabled(false), m_dropped(0)
#if TDL_PLATFORM == TDL_PLATFORM_SIM
	  , m_word(0), m_source(nullptr), m_reevaluate(false)
#endif
{
	TDL_ASSERT(m_core);
}

Tdl::Interrupt::~Interrupt()
{
	/* A subclass that forgot shutdown() */
	TDL_ASSERT(!m_enabled);
}

void Tdl::Interrupt::shutdown()
{
	if (m_enabled) {
		printf("TDL: interrupt %p destroyed while enabled\n", (void *)this);
		disable();
	}
#if TDL_PLATFORM == TDL_PLATFORM_SIM
	/* Until its core is done with it: off its queue (or the board's),
	 * and its handler over. Forever if that core is the caller's and
	 * it is masked: hence the warning above.
	 */
	while (m_word.load(std::memory_order_acquire) & (QUEUED | RUNNING))
		std::this_thread::yield();
#endif
}

void Tdl::Interrupt::set_callback(void (*fn)(void *ctx, int id), void *ctx, int id)
{
	m_fn = fn;
	m_ctx = ctx;
	m_id = id;
	m_emitter = nullptr;
}

void Tdl::Interrupt::set_event(AsyncEventEmitter *emitter, uint32_t type)
{
	m_emitter = emitter;
	m_type = type;
	m_fn = nullptr;
}

void Tdl::Interrupt::set_priority(unsigned int level)
{
	TDL_ASSERT(level < levels());
	m_level = level;
	m_level_set = true;
	/* From another core, it applies at the next enable() */
	if (Core::current() == m_core)
		hw_set_priority(level);
}

void Tdl::Interrupt::enable()
{
	TDL_ASSERT(Core::current() == m_core);
	if (m_level_set)
		hw_set_priority(m_level);
	m_enabled = true;
#if TDL_PLATFORM == TDL_PLATFORM_SIM
	m_word.fetch_or(ENABLED, std::memory_order_acq_rel);
#endif
	hw_enable(true);
#if TDL_PLATFORM == TDL_PLATFORM_SIM
	/* A level already active fires at once */
	if (m_source)
		m_source->mark(Sim::Object::REASON_EXTERNAL);
#endif
}

void Tdl::Interrupt::disable()
{
	hw_enable(false);
	m_enabled = false;
#if TDL_PLATFORM == TDL_PLATFORM_SIM
	/* What is already queued stays there, inert */
	m_word.fetch_and(~(ENABLED | PENDING), std::memory_order_acq_rel);
#endif
}

#if TDL_PLATFORM == TDL_PLATFORM_SIM
void Tdl::Interrupt::set_source(Sim::Object *source, bool reevaluate)
{
	m_source = source;
	m_reevaluate = reevaluate;
}

bool Tdl::Interrupt::trigger(uint64_t w, uint64_t desired)
{
	bool queue = false;

	if (w & ENABLED) {
		desired |= PENDING;
		/* Already on a list: pending is all it takes. (Running, its
		 * core took it off its queue: queued again, it runs again
		 * after.)
		 */
		if (!(w & QUEUED)) {
			desired |= QUEUED;
			queue = true;
		}
	}
	if (!m_word.compare_exchange_strong(w, desired, std::memory_order_acq_rel,
					    std::memory_order_relaxed))
		return false;
	if (!queue)
		return true;

	Sim::Board *b = Sim::Board::get();
	if (b && b->inside()) {
		/* Once the instant has settled */
		b->m_deliver.push_back(this);
		return true;
	}
	deliver();
	return true;
}

void Tdl::Interrupt::raise()
{
	for (;;) {
		uint64_t w = m_word.load(std::memory_order_relaxed);

		if (!(w & ENABLED) || trigger(w, w))
			return;
	}
}

void Tdl::Interrupt::deliver()
{
	m_core->m_pending[m_level].push(this);
	Core::kick(m_core);
}
#endif

/* Without a callback: the event, if any */
void Tdl::Interrupt::handler()
{
	if (m_emitter && !m_emitter->emit_async(m_type, event_data_t(this)))
		m_dropped++;
}

unsigned int Tdl::Interrupt::levels()
{
#if TDL_PLATFORM == TDL_PLATFORM_RP2040
#if PICO_RP2040
	return 4;
#else
	return 16;
#endif
#else
	return TDL_SIM_IRQ_LEVELS;
#endif
}
