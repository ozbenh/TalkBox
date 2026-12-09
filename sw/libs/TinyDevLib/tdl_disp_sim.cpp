#include "tdl_disp_sim.h"
#include "tdl_gpio_sim.h"

using namespace Tdl;

Tdl::DispSim::DispSim(coord_t width, coord_t height, image_format_t format)
	: Display(width, height, format, flag_can_read | flag_buffered_display),
	  m_fb(Pixmap::alloc(width, height, format)),
	  m_open(false),
	  m_mono_colour(0xffffff)
{
	m_config.width = width;
	m_config.height = height;
	m_config.grid = false;
	m_config.grid_colour = 0;
}

Tdl::DispSim::~DispSim()
{
	delete m_fb;
}

int Tdl::DispSim::setup(bool on)
{
	if (m_open)
		return ERR_OK;
	if (!m_fb)
		return ERR_MEMORY;
	m_config.lit_colour = m_format == fmt_mono ? m_mono_colour : 0xffffff;
	if (!Sim::window_open(m_config))
		return ERR_IO;
	m_open = true;
	m_rgb.resize((size_t)m_width * m_height);
	return ERR_OK;
}

/* The window shows the whole frame, whatever r says */
void Tdl::DispSim::refresh(const Rect *r)
{
	if (!m_open)
		return;
	for (coord_t y = 0; y < m_height; y++)
		for (coord_t x = 0; x < m_width; x++) {
			uint32_t p = m_fb->get_pixel(x, y);

			if (m_format == fmt_mono)
				p = p ? m_mono_colour : 0;
			else
				p = conv_pixel(p, m_format, fmt_32bpp);
			m_rgb[(size_t)y * m_width + x] = p;
		}
	Sim::window_show(m_rgb.data());
}

void Tdl::DispSim::display_enable(bool enable)
{
	if (m_open)
		Sim::window_panel(enable);
}

void Tdl::DispSim::set_mono_colour(uint32_t colour)
{
	m_mono_colour = colour;
}

void Tdl::DispSim::set_pixel_grid(bool enable, uint32_t colour)
{
	m_config.grid = enable;
	m_config.grid_colour = colour;
}

int Tdl::DispSim::add_button(const char *label, unsigned int gpio,
			     bool active_high, const char *key, uint32_t colour)
{
	if (m_open)
		return ERR_BUSY;
	m_config.buttons.push_back({ label, gpio, active_high, key ? key : "", colour, false });
	return ERR_OK;
}

int Tdl::DispSim::add_capture_button(const char *label, uint32_t colour)
{
	if (m_open)
		return ERR_BUSY;
	m_config.buttons.push_back({ label, 0, false, "", colour, true });
	return ERR_OK;
}

void Tdl::DispSim::__set_pixel(coord_t x, coord_t y, uint32_t p)
{
	m_fb->set_pixel(x, y, p);
}

uint32_t Tdl::DispSim::__get_pixel(coord_t x, coord_t y) const
{
	return m_fb->get_pixel(x, y);
}
