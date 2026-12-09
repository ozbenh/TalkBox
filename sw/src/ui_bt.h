#ifndef __UI_BT_H
#define __UI_BT_H

#include "tdl_page.h"
#include "tdl_text.h"

/* The Bluetooth pages: the remembered devices, then from there each
 * device, scanning and pairing. Returns the first one, to push.
 */
Tdl::Page *bt_page_new(Tdl::Font *title_font, Tdl::Font *item_font);

#endif /* __UI_BT_H */
