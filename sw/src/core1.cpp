/*
 * Core 1's world (core1.h)
 */
#include "core1_guard.h"
#include "core1.h"

Core1::Core1()
	: engine(&line), m_checks(&engine)
{
	engine.add(&keyboard);
	engine.add(&mouse);
	keyboard.attach(&loop);
	mouse.attach(&loop);
	m_checks.attach(&loop);
}

void Core1::start(unsigned int rx_pin, unsigned int tx_pin)
{
	line.configure(rx_pin, tx_pin);
	engine.start();
}

void Core1::run()
{
	for (;;)
		loop.poll();
}

void Core1::Checks::poll()
{
	/* The self-check stopped the transmitter: our replies don't reach the line, a wiring
	 * fault, which won't fix itself. The bomb (core 1's way of tb_panic()): only a reset
	 * brings ADB back
	 */
	if (m_engine->tx_fault())
		core1_guard_panic("ADB replies not seen on the line: check the wiring",
				  (uint32_t)(uintptr_t)__builtin_return_address(0));

	/* The guard's test */
	if (m_fault.load(std::memory_order_relaxed))
		core1_guard_test();
}
