/*
 * The cores, on the Pico (tdl_core.h)
 */
#include "pico/multicore.h"
#include "pico/platform.h"

#include "tdl_core.h"

using namespace Tdl;

Core Tdl::Core::s_table[NUM_CORES];

namespace {
	/* What core 1 runs, handed over by start_secondary() */
	Core *	s_start_core;
	void	(*s_start_fn)(void *ctx);
	void *	s_start_ctx;
}

unsigned int Tdl::Core::count()
{
	return NUM_CORES;
}

Core *Tdl::Core::current()
{
	return &s_table[get_core_num()];
}

void Tdl::Core::boot()
{
	Core *c = &s_table[0];

	c->m_num = 0;
	c->m_state.store(RUNNING, std::memory_order_release);
}

Core *Tdl::Core::start_secondary(unsigned int num, void (*fn)(void *ctx), void *ctx)
{
	if (num >= NUM_CORES || num == get_core_num())
		return nullptr;
	Core *c = &s_table[num];
	int idle = IDLE;
	if (!c->m_state.compare_exchange_strong(idle, STARTING))
		return nullptr;

	c->m_num = num;
	s_start_core = c;
	s_start_fn = fn;
	s_start_ctx = ctx;
	/* Core 1 marks itself running, then runs fn */
	multicore_launch_core1([]() {
		Core *self = s_start_core;
		void (*f)(void *) = s_start_fn;
		void *x = s_start_ctx;

		self->m_state.store(RUNNING, std::memory_order_release);
		f(x);
	});
	while (c->m_state.load(std::memory_order_acquire) != RUNNING)
		tight_loop_contents();
	return c;
}

int Tdl::run(int (*app_main)(int, char **), int argc, char **argv)
{
	Core::boot();
	return app_main(argc, argv);
}
