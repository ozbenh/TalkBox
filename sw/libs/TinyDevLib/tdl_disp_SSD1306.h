/*
 * Driver for SSD1306 screen
 */
#ifndef _DISP_SSD1306_H
#define _DISP_SSD1306_H

#include "tdl_display.h"
#include "tdl_i2c.h"
#include "tdl_gpio.h"

namespace Tdl {

	// XXX TODO: add rotation
	// XXX TODO: add SPI support

	class DispSSD1306 : public Display {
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

		/* The I2C address (carried by dev) is usually 0x3c, sometimes 0x3d.
		 *
		 * reset_gpio or INVALID if absent. GPIO configured externally
		 *
		 * max_contrast: the highest contrast register value the panel
		 * takes, which set_contrast(255) gives; 0 for the geometry's
		 * default (Adafruit_SSD1306's: 0xCF on a 128x64)
		 */
		DispSSD1306(I2CDev *dev, GPIOPin reset_gpio = GPIOPin::INVALID(),
			    geometry_t geo = geo_128_64, vcc_mode_t vcc = vcc_switchcap,
			    uint8_t max_contrast = 0);
		~DispSSD1306();

		/* Returns ERR_IO if the display doesn't respond */
		virtual int		setup(bool on = true);

		virtual void		clear();
		virtual void		refresh(const Rect *r = nullptr);

		virtual void		display_enable(bool enable);

		/* These take effect immediately (no refresh() needed).
		 * set_contrast(): 1 to 255 to 1 to max_contrast, in steps that
		 * look even, 0 turns the panel off, above 0 on (Display)
		 */
		virtual void		set_contrast(uint8_t level);
		void			set_invert(bool invert);

	protected:
		virtual void		__set_pixel(coord_t x, coord_t y, uint32_t p);
		virtual uint32_t	__get_pixel(coord_t x, coord_t y) const;

	private:
		int	cmds(const uint8_t *list, size_t len);
		int	init();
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

#endif /* _DISP_SSD1306_H */
