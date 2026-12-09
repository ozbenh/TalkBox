#ifndef __UI_WIFI_H
#define __UI_WIFI_H

#include "tdl_page.h"
#include "tdl_text.h"

/* The Wi-Fi pages: on or off, the state, setup and power save, then from there the
 * scan, joining, another network by name, and the saved networks. Returns the first
 * one, to push.
 */
Tdl::Page *wifi_page_new(Tdl::Font *title_font, Tdl::Font *item_font);

/* The state as a short line, for the Info page: "Off", "Joining", "Up", ... */
const char *wifi_state_name(void);

#endif /* __UI_WIFI_H */
