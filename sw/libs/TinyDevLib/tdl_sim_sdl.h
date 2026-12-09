#ifndef _TDL_SIM_SDL_H
#define _TDL_SIM_SDL_H

/*
 * The simulator's window, drawn with SDL3, for TDL_PLATFORM_SIM built
 * with TDL_SIM_SDL set to 1: the display (DispSim, tdl_disp_sim.h), its
 * buttons, which drive simulated GPIOs, and the keyboard and mouse,
 * captured for the application. Button labels are drawn with SDL3_ttf,
 * in fonts found through fontconfig.
 *
 * SDL runs on the main thread, which Tdl::run() keeps for it
 * (tdl_platform_sim.h). The functions below can be called from any
 * other thread.
 */

#include <cstdint>
#include <string>
#include <vector>

#include "tdl_common.h"

#if !TDL_SIM_SDL
#error tdl_sim_sdl.h needs TDL_SIM_SDL set to 1
#endif

union SDL_Event;

namespace Tdl {

	/* Internal to the simulator, used by DispSim. There is a single
	 * window, so a single DispSim.
	 */
	namespace Sim {
		struct Button {
			std::string	label;		/* UTF-8 */
			unsigned int	gpio;
			bool		active_high;	/* Level while pressed */
			std::string	key;		/* SDL key name, or empty */
			uint32_t	colour;		/* Of the label, 0xRRGGBB */
			/* Not a GPIO: captures the keyboard and mouse */
			bool		capture;
		};

		struct WindowConfig {
			int			width;
			int			height;
			bool			grid;
			uint32_t		grid_colour;
			/* Lit pixels, for the window's own buttons */
			uint32_t		lit_colour;
			std::vector<Button>	buttons;
		};

		/* Open the window. Called from the application thread, waits
		 * for the window to exist. Returns false if it could not be
		 * opened, or if run() isn't running the SDL loop.
		 */
		bool	window_open(const WindowConfig &config);

		/* Show a frame: width x height pixels, 0x00RRGGBB, no padding.
		 * Copied before returning.
		 */
		void	window_show(const uint32_t *pixels);

		/* The panel on or off. Off, the screen shows black, with
		 * "Panel off" above it.
		 */
		void	window_panel(bool on);

		/*
		 * The keyboard and mouse, captured for the application, to
		 * stand for devices plugged into the simulated board. The
		 * window's capture button (DispSim::add_capture_button())
		 * starts it; RELEASE_KEYS, or the window losing the focus,
		 * ends it. Meanwhile the title says how to end it, the board's
		 * buttons don't see the keyboard, and the mouse is hidden and
		 * reports motion only.
		 */
		struct Input {
			enum Kind {
				CAPTURE,	/* on: started; off: ended */
				KEY,		/* code: USB HID usage */
				MOTION,		/* dx, dy: window pixels */
				BUTTON,		/* code: 1 left, 2 middle, 3 right */
			}		kind;
			bool		on;	/* CAPTURE: on; KEY, BUTTON: down */
			unsigned int	code;
			float		dx, dy;
		};

#define TDL_SIM_RELEASE_KEYS	"Ctrl+Alt+G"

		/* Called on the SDL thread, for each input while captured,
		 * and when capture starts and ends. Auto-repeated keys are
		 * not passed on, nor the release keys' last one. nullptr for
		 * none.
		 */
		typedef void (*InputHandler)(const Input *input, void *ctx);
		void	set_input_handler(InputHandler handler, void *ctx);

		/*
		 * For Tdl::run() only, on the main thread: sdl_setup() once
		 * SDL is initialised and before the application starts (the
		 * window's title: the program's name), sdl_event() for each
		 * SDL event but the end of the program.
		 */
		bool	sdl_setup(const char *title);
		void	sdl_event(const SDL_Event *event);
	};
};

#endif /* _TDL_SIM_SDL_H */
