#ifndef _TDL_DISPLAY_H
#define _TDL_DISPLAY_H

#include "tdl_image.h"

namespace Tdl {

	class Display : public Image {
	public:
		/* Setup. This needs to be called one before use, it's where the
		 * HW will be initialized and is an opportunity to return an error
		 * (any negative number).
		 */
		virtual int	setup(bool on = true) = 0;

		/* Refresh display. Some display backends will only update the HW
		 * when this is called. This also provides smoother updates.
		 *
		 * With r, a backend that can sends only the part of the frame
		 * in r, clipped to the display, and the others send it all. A
		 * backend may round r out to what its panel takes, such as
		 * whole 8-pixel pages. Pass r only when nothing outside it
		 * changed since the last refresh.
		 */
		virtual void	refresh(const Rect *r = nullptr) = 0;

		/* Control display ON/OFF (optional) */
		virtual void	display_enable(bool enable) { };

		/* Contrast (optional): on OLEDs, the brightness. level is a
		 * generic scale, 1 to 255, which each driver maps to its
		 * panel's range; set_contrast(level) sets the contrast, then
		 * turns the panel on (display_enable(true)).
		 * set_contrast(0) turns the panel off (display_enable(false)).
		 * Before setup(), the level is only kept, for setup() to use;
		 * a later setup() keeps the last one set. Without contrast
		 * control (this default), only the panel on or off.
		 */
		virtual void	set_contrast(uint8_t level) { display_enable(level != 0); };

	protected:
		/* Return false if r, clipped to the display, is empty. Else
		 * set x0, y0, x1 and y1 to its first and last columns and rows,
		 * all of the display's for no r.
		 */
		bool		refresh_area(const Rect *r, coord_t *x0, coord_t *y0,
					     coord_t *x1, coord_t *y1) const
		{
			*x0 = r ? r->m_top_left.x : 0;
			*y0 = r ? r->m_top_left.y : 0;
			*x1 = r ? r->m_bot_right.x - 1 : m_width - 1;
			*y1 = r ? r->m_bot_right.y - 1 : m_height - 1;
			if (*x0 < 0)
				*x0 = 0;
			if (*y0 < 0)
				*y0 = 0;
			if (*x1 >= m_width)
				*x1 = m_width - 1;
			if (*y1 >= m_height)
				*y1 = m_height - 1;
			return *x0 <= *x1 && *y0 <= *y1;
		}

		/* Constructor */
		Display(coord_t width, coord_t height, image_format_t format,
			img_flags_t flags = flag_none)
			: Image(width, height, format, flags) {}
	};

};

#endif /* _TDL_DISPLAY_H */
