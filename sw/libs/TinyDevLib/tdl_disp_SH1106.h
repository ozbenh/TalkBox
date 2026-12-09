/*
 * Driver for SH1106 screen
 */
#ifndef _DISP_SH1106_H
#define _DISP_SH1106_H

#include "tdl_display.h"
#include "tdl_i2c.h"
#include "tdl_gpio.h"

namespace Tdl {

	// XXX TODO: add rotation
	// XXX TODO: add SPI support (I don't have HW...)

	class DispSH1106 : public Display {
	public:
		typedef enum {
			geo_128_64,
			geo_128_32,
			geo_96_16
		} geometry_t;

		typedef enum {
			vcc_switchcap,
			vcc_external,
		} vcc_mode_t;

		/* reset_gpio or -1 if absent. GPIO configured externally
		 *
		 * max_contrast: the highest contrast register value the panel
		 * takes, which set_contrast(255) gives; 0 for the geometry's
		 * default (Adafruit_SH1106's: 0xCF on a 128x64)
		 */
		DispSH1106(I2CDev *dev, GPIOPin reset_gpio = GPIOPin::INVALID(), geometry_t geo = geo_128_64,
			   vcc_mode_t vcc = vcc_switchcap, uint8_t max_contrast = 0);
		~DispSH1106();

		virtual int		setup(bool on = true);

		virtual void		clear();
		virtual void		draw_image(const Image *img, coord_t x, coord_t y);
		virtual void		blend_image(const Image *img, coord_t x, coord_t y,
						    uint32_t bpix = 0);
		virtual void		refresh(const Rect *r = nullptr);

		virtual void		display_enable(bool enable);

		/* Takes effect immediately (no refresh() needed): 1 to 255
		 * to 1 to max_contrast, in steps that look even, 0 turns the
		 * panel off, above 0 on (Display)
		 */
		virtual void		set_contrast(uint8_t level);

	protected:
		virtual void		__set_pixel(coord_t x, coord_t y, uint32_t p);
		virtual uint32_t	__get_pixel(coord_t x, coord_t y) const;

	private:
		void	cmd(uint8_t c);
		void	init();
		uint8_t	contrast_reg() const;

		static inline coord_t geo_to_width(geometry_t geo)
			{
				switch(geo) {
				default:
				case geo_128_64: return 128;
				case geo_128_32: return 128;
				case geo_96_16 : return 96;
				}
			}
		static inline coord_t geo_to_height(geometry_t geo)
			{
				switch(geo) {
				default:
				case geo_128_64: return 64;
				case geo_128_32: return 32;
				case geo_96_16 : return 16;
				}
			}
	
		I2CDev		*m_i2c;
		GPIOPin		m_reset_gpio;
		geometry_t	m_geo;
		vcc_mode_t	m_vcc_mode;
		unsigned int	m_start_col;
		/* The contrast level (Display's scale) and the register value
		 * it scales to at 255
		 */
		uint8_t		m_level;
		uint8_t		m_max_contrast;
		bool		m_initialized;

		/* Simplistic implementation, uses an in-memory buffer and always blit
		 * the complete content of it
		 */
		uint8_t		*m_pixbuf;
		size_t		m_pixbuf_size;
	};
};
	
#endif /* DISP_SH1106_H */
