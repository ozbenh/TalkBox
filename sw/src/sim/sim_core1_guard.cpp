/*
 * Core 1 off flash, in the simulator (core1_guard.h): no MPU, but the
 * mailbox works the same, and a fault can be made up
 */
#include <atomic>
#include <chrono>
#include <thread>

#include "tdl_common.h"
#include "tdl_core.h"

#include "core1_guard.h"

/* A data access at the start of flash (CFSR: DACCVIOL, MMARVALID) */
#define FAKE_CFSR	0x82u
#define FAKE_ADDRESS	0x10000000u

static Core1Bomb s_bomb;
static std::atomic<bool> s_bombed;

/* As the Pico's: post the bomb, and stop core 1's thread there */
[[noreturn]] static void bomb_out(void)
{
	s_bombed.store(true, std::memory_order_release);
	for (;;)
		std::this_thread::sleep_for(std::chrono::hours(1));
}

/* Core 1 is a thread TDL started (Tdl::Core) */
void core1_guard_start(void)
{
}

bool core1_guard_on_core1(void)
{
	Tdl::Core *c = Tdl::Core::current();

	return c && c->num() == 1;
}

void core1_guard_panic(const char *msg, uint32_t lr)
{
	s_bomb = Core1Bomb();
	s_bomb.cause = Core1Bomb::PANIC;
	s_bomb.msg = msg;
	s_bomb.lr = lr;
	bomb_out();
}

bool core1_guard_bomb(Core1Bomb *b)
{
	if (!s_bombed.load(std::memory_order_acquire))
		return false;
	*b = s_bomb;
	return true;
}

void core1_guard_test(void)
{
	s_bomb = Core1Bomb();
	s_bomb.cause = Core1Bomb::FAULT;
	s_bomb.pc = (uint32_t)(uintptr_t)__builtin_return_address(0);
	s_bomb.cfsr = FAKE_CFSR;
	s_bomb.mmfar = FAKE_ADDRESS;
	bomb_out();
}
