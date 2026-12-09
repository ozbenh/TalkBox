/*
 * Core 1 off flash, on the Pico (core1_guard.h). In RAM (ld/README), the
 * fault handler and the mailbox included.
 */
#include "pico.h"
#include "hardware/exception.h"
#include "hardware/sync.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/m33.h"
#include "hardware/structs/mpu.h"
#include "hardware/structs/scb.h"

#include "core1_guard.h"

/* The boot ROM's size */
#define ROM_SIZE		0x8000u

/* The peripherals: APB and AHB, then SIO */
#define PERIPH_BASE		0x40000000u
#define PERIPH_END		0x60000000u
#define SIO_END			0xe0000000u

/* Memory attributes (MAIR): normal, not cacheable; device */
#define ATTR_NORMAL		0
#define ATTR_DEVICE		1
#define MAIR0			(0x44u << (8 * ATTR_NORMAL) | 0x00u << (8 * ATTR_DEVICE))

/* RBAR's access permissions, privileged only (core 1 runs privileged) */
#define AP_RW			0u
#define AP_RO			2u

/* RBAR's shareability: the RAM is shared with core 0, so that atomics
 * (exclusive accesses) are seen by the global exclusive monitor
 */
#define SH_NONE			0u
#define SH_INNER		3u

static volatile Core1Bomb s_bomb;
static volatile bool s_bombed;

/* The MPU's region n: base to end (exclusive), 32-byte aligned */
static void region(unsigned int n, uint32_t base, uint32_t end, uint32_t sh, uint32_t ap,
		   bool xn, unsigned int attr)
{
	mpu_hw->rnr = n;
	mpu_hw->rbar = base | sh << 3 | ap << 1 | (xn ? 1u : 0u);
	mpu_hw->rlar = (end - 32) | attr << 1 | 1u;
}

/* Post the bomb (filled in by the caller, interrupts off), and spin:
 * core 0 does the rest (core1_stop())
 */
[[noreturn]] static void bomb_out(void)
{
	__dmb();
	s_bombed = true;
	__dmb();
	for (;;)
		__wfi();
}

/* The fault, with its stacked frame: r0-r3, r12, lr, pc, xPSR */
extern "C" [[noreturn]] void core1_fault(const uint32_t *frame)
{
	save_and_disable_interrupts();
	s_bomb.cause = Core1Bomb::FAULT;
	s_bomb.msg = nullptr;
	s_bomb.pc = frame[6];
	s_bomb.lr = frame[5];
	s_bomb.cfsr = scb_hw->cfsr;
	s_bomb.mmfar = scb_hw->mmfar;
	bomb_out();
}

/* MemManage: find the stacked frame, on the stack in use when it struck */
extern "C" __attribute__((naked)) void core1_memmanage(void)
{
	__asm volatile(
		"tst	lr, #4\n"
		"ite	eq\n"
		"mrseq	r0, msp\n"
		"mrsne	r0, psp\n"
		"b	core1_fault\n");
}

void core1_guard_start(void)
{
	exception_set_exclusive_handler(MEMMANAGE_EXCEPTION, core1_memmanage);

	mpu_hw->ctrl = 0;
	__dsb();
	mpu_hw->mair[0] = MAIR0;
	region(0, ROM_BASE, ROM_BASE + ROM_SIZE, SH_NONE, AP_RO, false, ATTR_NORMAL);
	region(1, SRAM_BASE, SRAM_END, SH_INNER, AP_RW, false, ATTR_NORMAL);
	region(2, PERIPH_BASE, PERIPH_END, SH_NONE, AP_RW, true, ATTR_DEVICE);
	region(3, SIO_BASE, SIO_END, SH_NONE, AP_RW, true, ATTR_DEVICE);

	/* MemManage faults of their own, not HardFaults; and no default
	 * map (PRIVDEFENA clear): what no region covers, flash included,
	 * faults. The PPB is not checked by the MPU.
	 */
	scb_hw->shcsr |= M33_SHCSR_MEMFAULTENA_BITS;
	mpu_hw->ctrl = M33_MPU_CTRL_ENABLE_BITS;
	__dsb();
	__isb();
}

bool core1_guard_on_core1(void)
{
	return get_core_num() == 1;
}

void core1_guard_panic(const char *msg, uint32_t lr)
{
	save_and_disable_interrupts();
	s_bomb.cause = Core1Bomb::PANIC;
	s_bomb.msg = msg;
	s_bomb.pc = 0;
	s_bomb.lr = lr;
	s_bomb.cfsr = 0;
	s_bomb.mmfar = 0;
	bomb_out();
}

bool core1_guard_bomb(Core1Bomb *b)
{
	if (!s_bombed)
		return false;
	__dmb();
	b->cause = s_bomb.cause;
	b->msg = s_bomb.msg;
	b->pc = s_bomb.pc;
	b->lr = s_bomb.lr;
	b->cfsr = s_bomb.cfsr;
	b->mmfar = s_bomb.mmfar;
	return true;
}

void core1_guard_test(void)
{
	(void)*(volatile uint32_t *)XIP_BASE;
}
