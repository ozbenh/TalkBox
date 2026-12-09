/*
 * Simulated board: running the application (tdl_platform_sim.h). The
 * cores are in tdl_core_thread.cpp.
 */
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>

#include "tdl_common.h"
#include "tdl_core.h"
#include "tdl_sim_board.h"

#if TDL_SIM_SDL

#include <SDL3/SDL.h>

#include "tdl_sim_sdl.h"

int Tdl::run(int (*app_main)(int, char **), int argc, char **argv)
{
	/* The board, which the application runs on a thread of its own or
	 * from one of its cores' poll loops
	 */
	new Sim::Board(Sim::Scheduler::PACE_REALTIME);

	if (!SDL_Init(SDL_INIT_VIDEO)) {
		fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
		return 1;
	}
	Uint32 ev_exit = SDL_RegisterEvents(1);
	if (!ev_exit) {
		fprintf(stderr, "SDL_RegisterEvents: %s\n", SDL_GetError());
		return 1;
	}

	/* Window title: the program's name */
	const char *title = "";
	if (argc > 0 && argv[0]) {
		const char *name = strrchr(argv[0], '/');
		title = name ? name + 1 : argv[0];
	}
	if (!Sim::sdl_setup(title))
		return 1;

	/* The application's thread is core 0 */
	std::thread([ev_exit, app_main, argc, argv]() {
		SDL_Event ev;

		Core::boot();

		SDL_zero(ev);
		ev.type = ev_exit;
		ev.user.code = app_main(argc, argv);
		SDL_PushEvent(&ev);
	}).detach();

	/* No SDL_Quit() on the way out: the application thread may still
	 * be running and pushing events. The process is about to exit.
	 */
	SDL_Event ev;
	while (SDL_WaitEvent(&ev)) {
		if (ev.type == SDL_EVENT_QUIT)
			return 0;
		if (ev.type == ev_exit)
			return ev.user.code;
		Sim::sdl_event(&ev);
	}
	fprintf(stderr, "SDL_WaitEvent: %s\n", SDL_GetError());
	return 1;
}

#else /* TDL_SIM_SDL */

int Tdl::run(int (*app_main)(int, char **), int argc, char **argv)
{
	new Sim::Board(Sim::Scheduler::PACE_REALTIME);
	Core::boot();
	return app_main(argc, argv);
}

#endif /* TDL_SIM_SDL */
