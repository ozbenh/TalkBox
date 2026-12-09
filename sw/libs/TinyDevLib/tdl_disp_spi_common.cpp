/*
 * Inspired from Adafruit
 */
#include <cstring>

#include "tdl_gpio.h"
#include "tdl_disp_spi_common.h"

using namespace Tdl;

// XXX TODO: Could be made to support both parallel and SPI...
// XXX TODO: Could consider such a thing as SPI DMA ? Will need to find the
//           right abstraction for that... endian gets in the way... maybe a
//           dedicated PIO program.. we'll see
// XXX TODO: Have a custom Pen subclass for faster drawing
// XXX TODO: Support 3-wires SPI
// XXX TODO: Make this non-SPI specific (parallel displays)

Tdl::DispSPICommon::DispSPICommon(SPIDev *dev, coord_t width, coord_t height,
				  image_format_t fmt, GPIOPin dc_gpio, GPIOPin reset_gpio)
	: Display(width, height, fmt),
	  m_spi(dev), m_dc(dc_gpio), m_reset(reset_gpio), m_drawing(false),
	  m_draw_count(0)
{
}

Tdl::DispSPICommon::~DispSPICommon()
{
}

void Tdl::DispSPICommon::reset()
{
	if (m_reset.is_valid()) {
		m_reset.set(true);
		Tdl::sleep_ms(1);
		m_reset.set(false);
		Tdl::sleep_ms(10);
		m_reset.set(true);
		Tdl::sleep_ms(1);
	}
}

void Tdl::DispSPICommon::clear()
{
	unsigned int chunk = c_draw_bufsize << 1;

	memset(m_draw_buffer, 0, chunk);
	m_spi->select();
	set_window(0, 0, m_width, m_height);
	unsigned int count;
	for (count = m_width * m_height * 2; count >= chunk; count -= chunk) {
		m_spi->write((uint8_t *)m_draw_buffer, chunk);
	}
	if (count)
		m_spi->write((uint8_t *)m_draw_buffer, count);
	m_spi->deselect();
}

inline void Tdl::DispSPICommon::__draw_flush()
{
	if (m_draw_count) {
		m_spi->write((uint8_t *)m_draw_buffer, m_draw_count << 1);
		m_draw_count = 0;
	}
}

inline void Tdl::DispSPICommon::__draw_append(uint16_t p)
{
	m_draw_buffer[m_draw_count++] = p;
	if (m_draw_count == c_draw_bufsize)
		__draw_flush();
}

inline void Tdl::DispSPICommon::__draw_start()
{
	m_drawing = true;
	m_draw_count = 0;
}

inline void Tdl::DispSPICommon::__draw_end()
{
	__draw_flush();
	m_drawing = false;
}

void Tdl::DispSPICommon::__set_pixel(coord_t x, coord_t y, uint32_t p)
{
	uint16_t p16 = cpu_to_be16(p);
	if (m_drawing) {
		__draw_append(p16);
		return;
	}
	m_spi->select();
	set_window(x, y, 1, 1);
	m_spi->write((uint8_t *)&p16, 2);
	m_spi->deselect();
}

uint32_t Tdl::DispSPICommon::__get_pixel(coord_t x, coord_t y) const
{
	/* Not supported */
	return 0;
}


void Tdl::DispSPICommon::draw_image(const Image *img, coord_t x, coord_t y)
{
	/* XXX TODO: We can do a MUCH faster implementation by directly
	 * accessing the maps and using shifts & masks ... this is the
	 * really dumb version
	 */

	/* The window has to be what the generic code below will actually
	 * fill, which is only the part of the image that's on the display
	 */
	coord_t wx = x, wy = y, x0, y0, w, h;
	if (!clip_blit(img, &wx, &wy, &x0, &y0, &w, &h))
		return;

	m_spi->select();
	set_window(wx, wy, w, h);
	__draw_start();
	Display::draw_image(img, x, y);
	__draw_end();
	m_spi->deselect();
}

void Tdl::DispSPICommon::blend_image(const Image *img, coord_t x, coord_t y,
				     uint32_t bpix)
{
	/* XXX TODO: We can do a MUCH faster implementation by directly
	 * accessing the maps and using shifts & masks ... this is the
	 * really dumb version
	 */
	m_spi->select();
	set_window(x, y, img->get_width(), img->get_height());
	Display::blend_image(img, x, y, bpix);
	m_spi->deselect();
}

inline void Tdl::DispSPICommon::dc_low()
{
	m_dc.set(0);
}

inline void Tdl::DispSPICommon::dc_high()
{
	m_dc.set(1);
}

int Tdl::DispSPICommon::command(uint8_t cmd, const uint8_t *data, size_t len)
{
	int rc;

	m_spi->select();
	dc_low();
	rc = m_spi->write(&cmd, 1);
	dc_high();
	if (len)
		rc = m_spi->write(data, len);
	m_spi->deselect();
	return rc;
}

int Tdl::DispSPICommon::commands(const uint8_t *cmd_p, size_t count)
{
	uint8_t cmd;

	while (count) {
		cmd = *(cmd_p++);
		if (!--count)
			return ERR_PARAM;
		uint8_t flags = *(cmd_p++);
		--count;
		uint8_t n_args = flags & 0x3f;
		if (count < n_args)
			return ERR_PARAM;
		command(cmd, cmd_p, n_args);
		count -= n_args;
		cmd_p += n_args;
		switch (flags & 0xc0) {
		case 0x80:
			Tdl::sleep_ms(100);
			break;
		case 0xc0:
			Tdl::sleep_ms(10);
			break;
		case 0x40:
			Tdl::sleep_ms(1);
			break;
		}
	}
	return 0;
}

