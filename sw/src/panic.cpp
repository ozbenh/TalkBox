/*
 * Fatal errors (panic.h)
 */
#include <cstdio>

#include "tdl_common.h"

#include "init.h"
#include "ui.h"
#include "core1_guard.h"
#include "panic.h"
#include "adb_power.h"
#include "log_subsystems.h"

/* The MemManage fault status bits (CFSR's low byte) */
#define MMFSR_IACCVIOL		0x01u	/* an instruction fetch */
#define MMFSR_DACCVIOL		0x02u	/* a data access */
#define MMFSR_MMARVALID		0x80u	/* MMFAR holds its address */

static Adb::Power *s_power;

void panic_set_power(Adb::Power *power)
{
	s_power = power;
}

/* The bomb, on core 0 */
[[noreturn]] static void bomb(const char *msg)
{
	static bool s_bombing;

	/* Again, from what it does: straight to the end */
	if (!s_bombing) {
		s_bombing = true;
		core1_stop();
		/* The poller won't run again to let go of ADB pin 2 */
		if (s_power)
			s_power->release();
		log_flush();
		printf("\n[panic] Sorry, a system error occurred: %s\n", msg);
		ui_panic(msg);
	}
	panic_halt();
}

/* In RAM: core 1 may call it, and must reach no flash on its way */
void TDL_RAM_FUNC(tb_panic)(const char *msg)
{
	if (core1_guard_on_core1())
		core1_guard_panic(msg, (uint32_t)(uintptr_t)__builtin_return_address(0));
	bomb(msg);
}

/* Core 1's bomb: its message, or its fault told as well as CFSR allows */
void Core1Watch::poll()
{
	Core1Bomb b;
	char msg[128];

	if (!core1_guard_bomb(&b))
		return;
	if (b.cause == Core1Bomb::PANIC)
		snprintf(msg, sizeof(msg), "core 1: %s", b.msg);
	else if (b.cfsr & MMFSR_IACCVIOL)
		snprintf(msg, sizeof(msg), "core 1 ran flash at %08lx, called from %08lx",
			 (unsigned long)b.pc, (unsigned long)b.lr);
	else if ((b.cfsr & (MMFSR_DACCVIOL | MMFSR_MMARVALID)) ==
		 (MMFSR_DACCVIOL | MMFSR_MMARVALID))
		snprintf(msg, sizeof(msg), "core 1 read or wrote %08lx at %08lx",
			 (unsigned long)b.mmfar, (unsigned long)b.pc);
	else
		snprintf(msg, sizeof(msg), "core 1 memory fault %02lx at %08lx, lr %08lx",
			 (unsigned long)(b.cfsr & 0xff), (unsigned long)b.pc,
			 (unsigned long)b.lr);
	bomb(msg);
}

/* Held since m_since: long enough, and the box restarts */
void RestartWatch::poll()
{
	if (!restart_buttons_held()) {
		m_held = false;
		return;
	}

	Tdl::TimeStamp now = Tdl::TimeStamp::now();
	if (!m_held) {
		m_held = true;
		m_since = now;
	} else if (m_since.diff_ms(now) >= RESTART_HOLD_MS) {
		printf("\n[restart] Prev, Next and Back held\n");
		restart();
	}
}
