#ifndef __CORE1_GUARD_H
#define __CORE1_GUARD_H

/*
 * Core 1 never touches flash: once set up, it runs from RAM only
 * (ld/README), so that core 0 can write flash (Bluetooth's pairing keys)
 * while it runs, the build marking it safe for that
 * (PICO_FLASH_ASSUME_CORE1_SAFE). tools/check_core1_ram.py checks it at
 * build time, as far as direct calls go.
 *
 * And at run time: core1_guard_start() turns on core 1's MPU, with
 * regions for the boot ROM, the RAM and the peripherals only, so that
 * any flash access faults.
 *
 * Core 1's bombs: a fault, or tb_panic() on core 1 (panic.h), posts its
 * cause in a mailbox and spins, interrupts off. Core 0 finds it with
 * core1_guard_bomb() and does the rest (Core1Watch): it stops core 1,
 * releases the ADB line, and bombs.
 *
 * In the simulator there is no MPU: core1_guard_start() does nothing,
 * core 1 is the thread the simulator started for it, and
 * core1_guard_test() posts a made-up fault.
 */

#include <cstdint>

/* The mailbox */
struct Core1Bomb {
	enum Cause {
		FAULT,		/* a memory fault: below, where and what */
		PANIC,		/* tb_panic() */
	};

	Cause		cause;
	const char *	msg;	/* PANIC: the message */
	uint32_t	pc;	/* FAULT: where it happened */
	uint32_t	lr;	/* FAULT: the caller of a function in flash;
				 * PANIC: tb_panic()'s caller */
	uint32_t	cfsr;	/* FAULT: what happened, the MemManage bits */
	uint32_t	mmfar;	/* FAULT: a data access's address, if CFSR says so */
};

/* On core 1, once it is set up: from now on, RAM only */
void		core1_guard_start(void);

/* Whether the caller runs on core 1 */
bool		core1_guard_on_core1(void);

/* On core 1, for tb_panic(): post the bomb, and stop. lr: the caller */
[[noreturn]] void core1_guard_panic(const char *msg, uint32_t lr);

/* On core 0: core 1's bomb, if it had one */
bool		core1_guard_bomb(Core1Bomb *b);

/* On core 1: read flash, to try the guard ('!' on the console) */
void		core1_guard_test(void);

#endif /* __CORE1_GUARD_H */
