/*
 * Common implementation for a bunch of SPI based displays
 */
#ifndef _DISP_SPI_COMMON_H
#define _DISP_SPI_COMMON_H

#include "tdl_display.h"
#include "tdl_spi.h"
#include "tdl_gpio.h"

namespace Tdl {

	// XXX TODO: add rotation
	// XXX TODO: add option to keep a smaller in-memory fb (8bpp rrrgggbb ?)
	//           and convert on blits

	class DispSPICommon : public Display {
	public:
		/* reset_gpio or -1 if absent. GPIO configured externally */
		DispSPICommon(SPIDev *dev, coord_t width, coord_t height,
			      image_format_t fmt, GPIOPin dc_gpio, GPIOPin reset_gpio);
		~DispSPICommon();

		virtual void		clear();
		virtual void		draw_image(const Image *img, coord_t x, coord_t y);
		virtual void		blend_image(const Image *img, coord_t x, coord_t y,
						    uint32_t bpix = 0);
		virtual void		refresh(const Rect *r = nullptr) {};

	protected:
		virtual void		__set_pixel(coord_t x, coord_t y, uint32_t p);
		virtual uint32_t	__get_pixel(coord_t x, coord_t y) const;

		void			reset();
		void			dc_low();
		void			dc_high();

		int			command(uint8_t cmd, const uint8_t *data = NULL, size_t len = 0);

		/* Process a command list. Each entry in the list is
		 * - A command byte. 0x00 is a NOP
		 * - A flag byte:
		 *   0x3f : Number of arguments (up to 63)
		 *   0xc0 : Delay after the command, one of:
		 *     0x80 : 100 ms
		 *     0xc0 :  10 ms
		 *     0x40 :   1 ms
		 * - 0 to N argument bytes
		 */
		int			commands(const uint8_t *cmd_p, size_t count);

		virtual int		set_window(coord_t x, coord_t y,
						   coord_t w, coord_t h) = 0;

		SPIDev		*m_spi;
		GPIOPin		m_dc;
		GPIOPin		m_reset;

	private:
		/* Use a small buffer in "fast drawing" mode to accumulate
		 * pixels to send in bulk to SPI. The buffer size can be
		 * adjusted to manage memory usage vs. perf
		 *
		 * This is especially useful on Linux when doing syscalls
		 * for SPI transfers. Another approach might be to do that
		 * bufferring in the Linux SPI backend instead but this
		 * will do for now. It helps a tiny bit with the Pico as well
		 * but in that case 16 bytes is sufficient.
		 */
		void			__draw_start();
		void			__draw_end();
		void			__draw_append(uint16_t p);
		void			__draw_flush();

		static const unsigned int	c_draw_bufsize = 128;
		bool				m_drawing;
		uint16_t			m_draw_buffer[c_draw_bufsize];
		unsigned int			m_draw_count;
	};
};
	
#endif /* _DISP_SPI_COMMON_H */
