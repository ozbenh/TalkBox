/*
 * Simulated display, for TDL_PLATFORM_SIM: a window on the desktop.
 */
#ifndef _TDL_DISP_SIM_H
#define _TDL_DISP_SIM_H

#include <vector>

#include "tdl_display.h"
#include "tdl_sim_sdl.h"

namespace Tdl {

	/* A buffered display of any size and format. Drawing goes to memory;
	 * refresh() shows it in the window, like a buffered panel such as
	 * the SSD1306.
	 *
	 * Only one per program (the simulator has one window), and the
	 * program must be started with Tdl::run().
	 */
	class DispSim : public Display {
	public:
		DispSim(coord_t width, coord_t height, image_format_t format);
		~DispSim();

		/* Opens the window. Returns ERR_IO if it can't. */
		virtual int		setup(bool on = true);

		virtual void		refresh(const Rect *r = nullptr);

		/* Off, the window shows the screen black, with "Panel off"
		 * above it
		 */
		virtual void		display_enable(bool enable);

		/* Colour of lit pixels of a mono display, 0xRRGGBB. White by
		 * default. Takes effect at the next refresh().
		 */
		void			set_mono_colour(uint32_t colour);

		/*
		 * Window options, set before setup()
		 */

		/* Hairlines between the pixels, in colour (0xRRGGBB). Black,
		 * the default, only shows between lit pixels; another colour
		 * shows the whole grid.
		 */
		void			set_pixel_grid(bool enable, uint32_t colour = 0);

		/* A button below the display. While it is held down with the
		 * mouse, or its key is held down in the window, the simulated
		 * GPIO gpio reads active_high, otherwise the opposite. A
		 * shift-click latches it down until it is shift-clicked again
		 * (or clicked, or its key pressed), for holding several at
		 * once. key is
		 * an SDL key name ("Up", "Return", "Escape"...), nullptr for
		 * none. label is UTF-8 and can be a symbol, drawn in colour
		 * (0xRRGGBB). Buttons are laid out left to right in the order
		 * they are added. Returns ERR_BUSY after setup().
		 */
		int			add_button(const char *label, unsigned int gpio,
						   bool active_high, const char *key = nullptr,
						   uint32_t colour = 0xe0e0e0);

		/* A button, after the others, that captures the keyboard and
		 * mouse for the application (Tdl::Sim::set_input_handler()).
		 * Returns ERR_BUSY after setup().
		 */
		int			add_capture_button(const char *label,
							   uint32_t colour = 0xe0e0e0);

	protected:
		virtual void		__set_pixel(coord_t x, coord_t y, uint32_t p);
		virtual uint32_t	__get_pixel(coord_t x, coord_t y) const;

	private:
		Pixmap *		m_fb;
		bool			m_open;
		uint32_t		m_mono_colour;
		Sim::WindowConfig	m_config;
		/* Frame converted for the window, 0x00RRGGBB */
		std::vector<uint32_t>	m_rgb;
	};
};

#endif /* _TDL_DISP_SIM_H */
