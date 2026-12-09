#ifndef _TDL_PEN_H
#define _TDL_PEN_H

#include "tdl_image.h"

// XXX TODO: pen modes that apply to every kind of drawing (invert,
//           patterns...)

namespace Tdl {

	/* A drawing context. Made directly for an image, or by the image's
	 * create_pen(), which may give a pen of its own kind.
	 */
	class Pen {
	public:
		/* Note: cursor can be negative. colour is 32bpp RGB value */
		Pen(Image *dest, uint32_t colour = 0x00ffffff,
		    offset_t cursor_x = 0, offset_t cursor_y = 0);

		/* Move cursor */
		inline void		moveto(offset_t x, offset_t y)
			{ m_curs_x = x; m_curs_y = y; }

		inline void		moveto(const Point &p)
			{ moveto(p.x, p.y); }

		/* Move cursor relative to where it is */
		inline void		move_by(offset_t dx, offset_t dy)
			{ m_curs_x += dx; m_curs_y += dy; }

		/* Query cursor */
		inline coord_t		get_x() const	{ return m_curs_x; }
		inline coord_t		get_y() const	{ return m_curs_y; }

		virtual void		set_pixel(coord_t x, coord_t y, uint32_t colour);
		inline void		set_pixel(const Point &p, uint32_t colour)
			{ set_pixel(p.x, p.y, colour); }

		/* Flush pixels. Some backends will draw into a temporary buffer
		 * which only be copied to the display when this is called. It's
		 * otherwise a no-op
		 */
		virtual void		flush() { }

		/* Set colour (32-bit RGB value, will be converted) for drawing
		 * operations
		 */
		virtual void		set_colour(uint32_t colour);

		/* Width of lines and rectangle outlines, 1 by default. Lines
		 * are centred on the line given, the extra pixel of an even
		 * width going right or down, and have square ends. A rectangle
		 * given by its size, rect() and rect_by(), grows inward: it
		 * stays within its w by h pixels. One given by its corners,
		 * rect_to(), grows outward: the corners are the inner edge of
		 * its outline. Fills ignore it.
		 */
		void			set_width(coord_t width);

		/*
		 * Drawing, in the pen's colour, clipped to the image.
		 *
		 * The xxx_to() and xxx_by() methods start from the cursor and
		 * move it: xxx_to() to the destination (x, y) they are given,
		 * like moveto(), xxx_by() to the far end of what they drew.
		 * The others don't touch the cursor.
		 */

		/* Line from (x1, y1) to (x2, y2), both included */
		void			line(coord_t x1, coord_t y1, coord_t x2, coord_t y2);
		void			line_to(coord_t x, coord_t y);

		/* Rectangle of w by h pixels with its top left corner at (x, y):
		 * its outline, or all of it for fill_rect
		 */
		void			rect(coord_t x, coord_t y, coord_t w, coord_t h);
		void			fill_rect(coord_t x, coord_t y, coord_t w, coord_t h);

		/* Rectangle with the cursor and (x, y) as opposite corners */
		void			rect_to(coord_t x, coord_t y);
		void			fill_rect_to(coord_t x, coord_t y);

		/* Rectangle of w by h pixels with its top left corner at the
		 * cursor, which ends up on the opposite corner
		 */
		void			rect_by(coord_t w, coord_t h);
		void			fill_rect_by(coord_t w, coord_t h);

	protected:
		Image *m_dest;
		offset_t m_curs_x;
		offset_t m_curs_y;
		uint32_t m_conv_colour;
		coord_t m_width;
	};
};

#endif /* _TDL_PEN_H */
