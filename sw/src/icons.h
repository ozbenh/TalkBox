#ifndef __ICONS_H
#define __ICONS_H

#include "tdl_pen.h"

#include <cstdint>

/* A small monochrome icon. They are drawn as text in src/icons/NAME.txt,
 * which tools/mkicons.py turns into "const Icon icon_NAME" in a generated
 * icons.cpp. The bits are packed as in TDL's PixmapMono: one bit per
 * pixel, row after row with no padding, most significant bit first. A
 * lit pixel is drawn, the others are left alone.
 */
struct Icon {
	Tdl::coord_t		width;
	Tdl::coord_t		height;
	const uint8_t *		bits;
};

extern const Icon icon_keyboard;
extern const Icon icon_mouse;
extern const Icon icon_localtalk;
extern const Icon icon_wifi_1;
extern const Icon icon_wifi_2;
extern const Icon icon_wifi_3;
extern const Icon icon_wifi_4;

/* Wi-Fi signal strength, 1 to 4 bars: *icon_wifi_bars[bars - 1]. No
 * signal is 4 bars crossed out.
 */
extern const Icon *const icon_wifi_bars[4];

/* Two arrows, the one on top pointing right: the main screen blinks them
 * while LocalTalk frames go through the box
 */
extern const Icon icon_activity;

extern const Icon icon_bluetooth;
extern const Icon icon_usb;
extern const Icon icon_spinner_1;
extern const Icon icon_spinner_2;
extern const Icon icon_spinner_3;
extern const Icon icon_spinner_4;

/* Busy spinner: show the frames in turn, it turns clockwise */
extern const Icon *const icon_spinner[4];

/* The bomb (panic.h) */
extern const Icon icon_bomb;

/* Draw icon with its top left corner at (x, y). Crossed: with a diagonal
 * stroke through it, for "not available".
 */
void draw_icon(Tdl::Pen &pen, Tdl::coord_t x, Tdl::coord_t y, const Icon &icon,
	       bool crossed = false);

#endif /* __ICONS_H */
