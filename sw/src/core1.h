#ifndef __CORE1_H
#define __CORE1_H

/*
 * Core 1's world: TalkBox's ADB devices (the line driver, adb_line_pio.h, the engine,
 * adb_engine.h, with the keyboard and the mouse, and their pollers) on core 1's own poll loop.
 * The LocalTalk Engine (net/localtalk/engine.h) runs on that loop too when placement.h puts it on
 * core 1; whoever launches core 1 starts it there (init.h), and core 0 prints its log
 * (net/localtalk/log.h).
 *
 * Made by core 0, which then feeds the keyboard and the mouse (hid2adb.h) and reads the
 * engine's getters. Core 1 itself calls start(), so that the engine's interrupts are core 1's,
 * then run(), for ever. The same on the Pico and in the simulator: only who launches core 1
 * differs (init.h).
 *
 * If the engine's self-check stops the transmitter (our replies don't reach the line: a wiring
 * fault), core 1 bombs (core1_guard.h): only a reset brings ADB back.
 */

#include <atomic>

#include "tdl_common.h"
#include "tdl_poll.h"

#include "adb_line_pio.h"
#include "adb_engine.h"
#include "adb_keyboard.h"
#include "adb_mouse.h"

class Core1 {
public:
	Core1();

	/* On core 1: ADB's pins */
	void		start(unsigned int rx_pin, unsigned int tx_pin);
	[[noreturn]] void run();

	/* Make core 1 read flash at its next poll, to test core1_guard.h */
	inline void	fault_test()		{ m_checks.fault_test(); }

	Tdl::PollLoop	loop;
	Adb::LineDriverPio line;
	Adb::Engine	engine;
	Adb::Keyboard	keyboard;
	Adb::Mouse	mouse;

private:
	/* Core 1's checks: the self-check's bomb, and the fault test */
	class Checks : public Tdl::Poller {
	public:
		Checks(const Adb::Engine *engine) : m_engine(engine), m_fault(false) { }

		inline void	fault_test()		{ m_fault = true; }
		virtual void	poll() override;

	private:
		const Adb::Engine *m_engine;
		std::atomic<bool> m_fault;
	};

	Checks		m_checks;
};

#endif /* __CORE1_H */
