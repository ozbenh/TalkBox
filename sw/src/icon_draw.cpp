/*
 * Drawing the icons. The icons themselves are drawn as text in
 * src/icons/ and turned into icons.cpp by tools/mkicons.py at build time.
 */
#include "icons.h"

const Icon *const icon_wifi_bars[4] = {
	&icon_wifi_1, &icon_wifi_2, &icon_wifi_3, &icon_wifi_4,
};

const Icon *const icon_spinner[4] = {
	&icon_spinner_1, &icon_spinner_2, &icon_spinner_3, &icon_spinner_4,
};

void draw_icon(Tdl::Pen &pen, Tdl::coord_t x, Tdl::coord_t y, const Icon &icon,
	       bool crossed)
{
	/* One bit per pixel, row after row, most significant bit first */
	for (Tdl::coord_t r = 0; r < icon.height; r++)
		for (Tdl::coord_t c = 0; c < icon.width; c++) {
			unsigned int n = r * icon.width + c;
			if ((icon.bits[n >> 3] >> (7 - (n & 7))) & 1)
				pen.set_pixel(x + c, y + r, 0xffffff);
		}

	if (!crossed)
		return;

	/* A stroke at exactly 45 degrees through the icon's centre, from
	 * bottom left to top right, a little longer than the icon's
	 * smaller side, though one pixel shorter at the bottom so that it
	 * stays clear of what is under the icon. Two pixels wide, with a
	 * black line on each side so that it stands out from what it
	 * crosses.
	 */
	Tdl::coord_t cx = x + icon.width / 2, cy = y + icon.height / 2;
	Tdl::coord_t l = (icon.width < icon.height ? icon.width : icon.height) / 2 + 2;
	Tdl::coord_t x0 = cx - l + 1, y0 = cy + l - 1, x1 = cx + l, y1 = cy - l;

	pen.set_colour(0);
	pen.line(x0 - 1, y0, x1 - 1, y1);
	pen.line(x0 + 2, y0, x1 + 2, y1);
	pen.set_colour(0xffffff);
	pen.line(x0, y0, x1, y1);
	pen.line(x0 + 1, y0, x1 + 1, y1);
}
