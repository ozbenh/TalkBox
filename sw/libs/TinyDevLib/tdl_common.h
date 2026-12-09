#ifndef _TDL_COMMON_H
#define _TDL_COMMON_H

#include <cstdint>

#include "tdl_endian.h"

/* Debug. Build with TDL_DEBUG defined (-DTDL_DEBUG) for internal
 * consistency checks: TDL_ASSERT(x) prints the failed check and aborts.
 * Without it the checks compile to nothing. Independent of NDEBUG, which
 * release builds define.
 */
#ifndef TDL_DEBUG
#define TDL_DEBUG 0
#endif

#if TDL_DEBUG
#include <cstdio>
#include <cstdlib>
#endif

namespace Tdl {

	/* Types */
	const int ERR_OK		= 0;
	const int ERR_ERROR		= -1;	/* Generic error */
	const int ERR_MEMORY		= -2;	/* Out of memory */
	const int ERR_IO		= -3;	/* IO error */
	const int ERR_UNSUPPORTED	= -4;	/* Unsupported function or format */
	const int ERR_PARAM		= -5;   /* Invalid argument */
	const int ERR_BUSY		= -6;   /* Resource busy */
	const int ERR_NOT_FOUND		= -7;   /* Requested item not found */

	/* See TDL_DEBUG above */
#if TDL_DEBUG
	[[noreturn]] inline void assert_failed(const char *expr, const char *file, int line)
	{
		/* stderr: not buffered, abort() would lose a buffered message */
		fprintf(stderr, "TDL_ASSERT failed: %s at %s:%d\n", expr, file, line);
		abort();
	}
#define TDL_ASSERT(x)	do {						\
		if (!(x))						\
			Tdl::assert_failed(#x, __FILE__, __LINE__);	\
	} while (0)
#else
#define TDL_ASSERT(x)	do { } while (0)
#endif

	/* TDL Platform definitions. They must be distinct numbers: #if
	 * treats an undefined name as 0, so names like "rp2040" and "sim"
	 * would all compare equal to each other.
	 *
	 * SIM is a simulated board on a desktop machine (window for the
	 * display), see tdl_platform_sim.h.
	 */
	#define TDL_PLATFORM_LINUX		1
	#define TDL_PLATFORM_RP2040		2
	#define TDL_PLATFORM_SIM		3

#ifndef TDL_PLATFORM
	#error TDL_PLATFORM must be defined
#endif
};

	/* Vague abstration.. TODO.. add a TDL platform class ? */
#if TDL_PLATFORM == TDL_PLATFORM_RP2040
#include "tdl_platform_rp2040.h"
#elif TDL_PLATFORM == TDL_PLATFORM_LINUX
#include "tdl_platform_linux.h"
#elif TDL_PLATFORM == TDL_PLATFORM_SIM
#include "tdl_platform_sim.h"
#else
#error Unknown TDL_PLATFORM
#endif

#include <atomic>

/* Code that must run from RAM, never from flash (an interrupt handler
 * that runs while the flash is written, or a core kept off flash): put
 * where the SDK's __not_in_flash_func() goes, around the name. Nothing
 * off the Pico.
 */
#if TDL_PLATFORM == TDL_PLATFORM_RP2040
#define TDL_RAM_FUNC(name)	__not_in_flash_func(name)
#else
#define TDL_RAM_FUNC(name)	name
#endif

namespace Tdl {
	/* Stops the compiler from moving memory accesses across it, and
	 * nothing more (no fence for the other cores)
	 */
	static inline void compiler_barrier()
	{
		std::atomic_signal_fence(std::memory_order_seq_cst);
	}

	/* Random utilities */
	static inline unsigned int log2_u(unsigned int x)
	{
		/* Shouldn't happen but ... */
		if (x == 0)
			return 0;
		return 31u - __builtin_clz(x);
	}
	static inline unsigned int log2_ul(unsigned long x)
	{
		/* Shouldn't happen but ... */
		if (x == 0)
			return 0;
		return (sizeof(x) * 8 - 1) - __builtin_clzl(x);
	}
};

#endif /* _TDL_COMMON_H */
