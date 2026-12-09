#include <algorithm>
#include <cstdlib>

#include "tdl_pen.h"

using namespace Tdl;

Tdl::Pen::Pen(Image *dest, uint32_t colour, offset_t cursor_x, offset_t cursor_y)
	: m_dest(dest), m_curs_x(cursor_x), m_curs_y(cursor_y), m_width(1)
{
	set_colour(colour);
}

void Tdl::Pen::set_pixel(coord_t x, coord_t y, uint32_t colour)
{
	m_dest->set_pixel(x, y, Image::conv_pixel(colour, fmt_32bpp, m_dest->m_format));
}

void Tdl::Pen::set_colour(uint32_t colour)
{
	m_conv_colour = Image::conv_pixel(colour, fmt_32bpp, m_dest->get_format());
}

void Tdl::Pen::set_width(coord_t width)
{
	m_width = width < 1 ? 1 : width;
}

void Tdl::Pen::fill_rect(coord_t x, coord_t y, coord_t w, coord_t h)
{
	coord_t x_end = x + w, y_end = y + h;

	/* Clip once here rather than for every pixel */
	if (x < 0)
		x = 0;
	if (y < 0)
		y = 0;
	if (x_end > m_dest->get_width())
		x_end = m_dest->get_width();
	if (y_end > m_dest->get_height())
		y_end = m_dest->get_height();

	for (coord_t yl = y; yl < y_end; yl++) {
		for (coord_t xl = x; xl < x_end; xl++)
			m_dest->__set_pixel(xl, yl, m_conv_colour);
	}
}

void Tdl::Pen::line(coord_t x1, coord_t y1, coord_t x2, coord_t y2)
{
	coord_t dx = x2 - x1, dy = y2 - y1;
	coord_t sx = 1, sy = 1;

	/* The pen is a square of m_width pixels, centred on each pixel of
	 * the line, the extra pixel of an even width right or down
	 */
	coord_t w = m_width, o = -((w - 1) / 2);

	if (dx < 0) {
		dx = -dx;
		sx = -1;
	}
	if (dy < 0) {
		dy = -dy;
		sy = -1;
	}

	if (dy == 0) {
		/* Horizontal (or a single point) */
		fill_rect((sx > 0 ? x1 : x2) + o, y1 + o, dx + w, w);
	} else if (dx == 0) {
		/* Vertical */
		fill_rect(x1 + o, (sy > 0 ? y1 : y2) + o, w, dy + w);
	} else {
		/* Bresenham, in the form that handles every direction */
		coord_t err = dx - dy;
		coord_t x = x1, y = y1;

		for (;;) {
			if (w == 1)
				m_dest->set_pixel(x, y, m_conv_colour);
			else
				fill_rect(x + o, y + o, w, w);
			if (x == x2 && y == y2)
				break;
			coord_t e2 = 2 * err;
			if (e2 > -dy) {
				err -= dy;
				x += sx;
			}
			if (e2 < dx) {
				err += dx;
				y += sy;
			}
		}
	}
}

void Tdl::Pen::rect(coord_t x, coord_t y, coord_t w, coord_t h)
{
	coord_t t = m_width;

	if (w <= 0 || h <= 0)
		return;

	/* The outline grows inward. Thick enough to leave no inside, it
	 * is all of it
	 */
	if (w <= 2 * t || h <= 2 * t) {
		fill_rect(x, y, w, h);
		return;
	}

	/* Top and bottom, then what is left of the sides between them */
	fill_rect(x, y, w, t);
	fill_rect(x, y + h - t, w, t);
	fill_rect(x, y + t, t, h - 2 * t);
	fill_rect(x + w - t, y + t, t, h - 2 * t);
}

void Tdl::Pen::line_to(coord_t x, coord_t y)
{
	line(m_curs_x, m_curs_y, x, y);
	moveto(x, y);
}

void Tdl::Pen::rect_to(coord_t x, coord_t y)
{
	/* The corners are the inner edge: the outline grows outward */
	coord_t g = m_width - 1;

	rect(std::min(m_curs_x, x) - g, std::min(m_curs_y, y) - g,
	     std::abs(x - m_curs_x) + 1 + 2 * g, std::abs(y - m_curs_y) + 1 + 2 * g);
	moveto(x, y);
}

void Tdl::Pen::fill_rect_to(coord_t x, coord_t y)
{
	fill_rect(std::min(m_curs_x, x), std::min(m_curs_y, y),
		  std::abs(x - m_curs_x) + 1, std::abs(y - m_curs_y) + 1);
	moveto(x, y);
}

void Tdl::Pen::rect_by(coord_t w, coord_t h)
{
	/* Given by its size: the outline grows inward, as for rect() */
	if (w > 0 && h > 0) {
		rect(m_curs_x, m_curs_y, w, h);
		moveto(m_curs_x + w - 1, m_curs_y + h - 1);
	}
}

void Tdl::Pen::fill_rect_by(coord_t w, coord_t h)
{
	if (w > 0 && h > 0)
		fill_rect_to(m_curs_x + w - 1, m_curs_y + h - 1);
}
