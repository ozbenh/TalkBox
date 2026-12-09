/*
 * Driver for SSD1351 screen
 */
#ifndef _DISP_SSD1351_H
#define _DISP_SSD1351_H

#include "tdl_disp_spi_common.h"

namespace Tdl {

	// XXX TODO: add rotation
	// XXX TODO: add option to keep a smaller in-memory fb (8bpp rrrgggbb ?)
	//           and convert on blits

	class DispSSD1351 : public DispSPICommon {
	public:
		/* reset_gpio or -1 if absent. GPIO configured externally */
		DispSSD1351(SPIDev *dev, GPIOPin dc_gpio,
			    coord_t width = 128, coord_t height = 128,
			    GPIOPin reset_gpio = GPIOPin::INVALID());
		~DispSSD1351();

		virtual int		setup(bool on = true);

		virtual void		display_enable(bool enable);

	protected:
		virtual int		set_window(coord_t x, coord_t y,
						   coord_t w, coord_t h);

	};
};
	
#endif /* DISP_SSD1351_H */
