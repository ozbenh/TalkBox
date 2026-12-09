#ifndef _TDL_PLATFORM_SIM_H
#define _TDL_PLATFORM_SIM_H

/*
 * Simulated board, running on a desktop machine (Linux, macOS).
 *
 * Time and sleeps are the Linux ones (the wall clock), or the simulated
 * clock with TDL_SIM_SIMULATED_TIME. The board's parts:
 *
 *	tdl_sim_board.h	the board: nets, models, clocked objects
 *	tdl_gpio_sim.h	simulated GPIOs, the chip's pads on the board
 *	tdl_sim_sdl.h	with TDL_SIM_SDL set to 1: a window, for the
 *			display (DispSim, tdl_disp_sim.h) and its buttons,
 *			drawn with SDL3
 *
 * main() should just be:
 *
 *	int main(int argc, char **argv)
 *	{
 *		return Tdl::run(app_main, argc, argv);
 *	}
 *
 * Without SDL, run() just calls app_main.
 *
 * With SDL, which must run on the process's main thread (macOS requires
 * it), run() keeps the main thread for SDL and runs the application in a
 * second thread. It returns when app_main returns (with its value) or
 * when the window is closed (0). In the latter case the application
 * thread is still running and is simply dropped when the process exits.
 *
 * The application's thread is the chip's first core, core 0 (tdl_core.h).
 *
 * run() also creates the board (Sim::Board::get(), tdl_sim_board.h),
 * paced in real time; the application runs it, on a thread of its own
 * (start_thread()) or from one of its cores' poll loops (attach()).
 */

/* The window, with SDL3: 1 to build it in, 0 (the default) without */
#ifndef TDL_SIM_SDL
#define TDL_SIM_SDL	0
#endif

/* The default clock (TimeStamp, sleep_ms()...): 1 for the simulated
 * clock (Sim::clock_us(), tdl_sim_sched.h), 0 (the default) for the wall
 * clock
 */
#ifndef TDL_SIM_SIMULATED_TIME
#define TDL_SIM_SIMULATED_TIME	0
#endif

#include "tdl_platform_linux.h"

namespace Tdl {

	int run(int (*app_main)(int, char **), int argc, char **argv);

	namespace Sim {
		/* rand32()'s seed */
		void	seed_rand(uint64_t seed);
	};

};

#endif /* _TDL_PLATFORM_SIM_H */
