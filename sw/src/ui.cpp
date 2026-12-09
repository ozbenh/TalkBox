#include <stdio.h>
#include <string.h>

#include "tdl_common.h"
#include "tdl_text.h"
#include "tdl_page.h"
#include "tdl_list_page.h"
#include "tdl_edit_page.h"
#include "tdl_event.h"
#include "tdl_kvstore.h"
#include "tdl_ina226.h"

/* Fonts: bold for titles; for the rest, the one chosen in Settings */
#define PROGMEM
#include "PixelFonts/pixelfont_13x7_semibold.h"
#include "PixelFonts/pixelfont_9x5_thin.h"
#include "mufonts/muMatrix8ptRegular.h"
#include "misc-fixed/misc_fixed_5x7.h"
#include "misc-fixed/misc_fixed_6x10.h"
#define TITLE_FONT	pixelfont_13x7_semibold

#include "init.h"
#include "events.h"
#include "ui.h"
#include "icons.h"
#include "bt.h"
#include "hid_manager.h"
#include "ui_bt.h"
#include "net/wifi.h"
#include "ui_wifi.h"
#include "net/manager.h"
#include "adb_power.h"
#include "log_subsystems.h"

/* The main screen: the title, then the keyboard and mouse on the left and
 * the network on the right. The left part takes this share of the width.
 */
#define MAIN_LEFT_PERCENT	50

/* Room kept under the icons, for how the keyboard and mouse are connected
 * (and maybe battery levels later)
 */
#define MAIN_BOTTOM_SPACE	12

/* The gap between the Bluetooth logo and the USB trident under an icon */
#define MAIN_BADGE_GAP		2

/* Where the keyboard icon starts, from the left edge */
#define MAIN_KEYBOARD_X		4

/* How often the main screen looks for LocalTalk frames that went through the box.
 * It shows the activity arrows for one such period after it sees some, and hides
 * them for the next, so they blink while the traffic lasts.
 */
#define MAIN_ACTIVITY_MS	250

/* The font of the LocalTalk mode's label under its icon on the main screen */
#define LABEL_FONT	pixelfont_9x5_thin

/* The text fonts to choose from */
struct TextFont {
	const char *	name;
	const GFXfont *	data;
};

static const TextFont TEXT_FONTS[] = {
	{ "PixelFont",		&pixelfont_9x5_thin },
	{ "Fixed",		&misc_fixed_6x10 },
	{ "Fixed Small",	&misc_fixed_5x7 },
	{ "muMatrix",		&muMatrix8ptRegular },
};
#define TEXT_FONT_COUNT	(sizeof(TEXT_FONTS) / sizeof(TEXT_FONTS[0]))
#define TEXT_FONT_DEFAULT	3	/* muMatrix */

/* The display's brightness: levels 1 to BRIGHTNESS_LEVELS (never off),
 * spread evenly over the page stack's normal contrast, 1 to 255 (the
 * driver's ramp makes even steps look even)
 */
#define BRIGHTNESS_LEVELS	10
#define BRIGHTNESS_DEFAULT	10

/* The screen saver, after SAVER_S without a key: none, the display off, which also
 * takes the status pages back to the main screen, or the display at its lowest
 * contrast, the page still shown and drawn
 */
enum Saver { SAVER_NONE, SAVER_OFF, SAVER_DIM, SAVER_COUNT };
#define SAVER_DEFAULT		SAVER_OFF
#define SAVER_S			30

static const char *const SAVER_NAMES[SAVER_COUNT] = {
	"Disabled", "Screen off", "Screen dim",
};

/* The brightness page's bar: its height, and the gap inside its outline */
#define BRIGHTNESS_BAR_H	12
#define BRIGHTNESS_BAR_GAP	2

/* Their names, for the selector */
static const char *g_font_names[TEXT_FONT_COUNT];

static Tdl::Display	*g_disp;
static Tdl::Font	*g_title_font;
/* For the small labels on the main screen */
static Tdl::Font	*g_label_font;
/* TEXT_FONTS[g_font_index]'s: deleted as an AdafruitFont (Tdl::Font has
 * no virtual destructor)
 */
static Tdl::AdafruitFont *g_font;
static unsigned int	g_font_index;
static Tdl::PageStack	*g_stack;
static Tdl::KVStore	*g_settings;
/* The brightness level shown, and the screen saver */
static unsigned int	g_brightness;
static unsigned int	g_saver;

/* The settings kept: the text font's name */
static const uint32_t SETTING_FONT = Tdl::kv_key("FONT");
/* the brightness level, one byte */
static const uint32_t SETTING_BRIGHTNESS = Tdl::kv_key("BRIT");
/* and the screen saver, one byte */
static const uint32_t SETTING_SAVER = Tdl::kv_key("SAVR");
/* 'p' on the console */
static void		(*g_power_key)(void);
/* What the Info page reads ADB's +5 V and our current from (ui_set_power()) */
static const Adb::Power	*g_power;
static Tdl::INA226	*g_power_monitor;
/* '!' on the console */
static void		(*g_fault_test)(void);
static Net::Manager	*g_net;
static void		(*g_at_info_filter)(void);

/* Text font i, loaded and given to every page: only the chosen one is
 * loaded (each takes RAM for its glyphs)
 */
static void choose_font(unsigned int i)
{
	Tdl::AdafruitFont *old = g_font;

	g_font = new Tdl::AdafruitFont(TEXT_FONTS[i].data);
	g_font_index = i;
	if (old) {
		g_stack->set_pages_fonts(nullptr, g_font);
		delete old;
	}
}

/* The text font kept, else the default */
static unsigned int kept_font(void)
{
	char name[32];
	int n = g_settings->get(SETTING_FONT, name, sizeof(name) - 1);

	if (n <= 0 || n >= (int)sizeof(name))
		return TEXT_FONT_DEFAULT;
	name[n] = 0;
	for (unsigned int i = 0; i < TEXT_FONT_COUNT; i++)
		if (!strcmp(TEXT_FONTS[i].name, name))
			return i;
	return TEXT_FONT_DEFAULT;
}

/* The display at brightness level, at once; blanked, it stays off, and dimmed, it is
 * at the lowest contrast
 */
static void set_brightness(unsigned int level)
{
	g_brightness = level;
	g_stack->set_contrast(1 + (level - 1) * 254 / (BRIGHTNESS_LEVELS - 1),
			      g_saver == SAVER_DIM ? 1 : 0);
}

/* The screen saver, at once */
static void set_saver(unsigned int saver)
{
	g_saver = saver;
	g_stack->set_autodim(saver == SAVER_DIM);
	g_stack->set_autoblank(saver == SAVER_NONE ? 0 : SAVER_S);
	set_brightness(g_brightness);
}

/* The screen saver kept, else the default */
static unsigned int kept_saver(void)
{
	uint8_t saver;

	if (g_settings->get(SETTING_SAVER, &saver, 1) != 1 || saver >= SAVER_COUNT)
		return SAVER_DEFAULT;
	return saver;
}

/* The brightness level kept, else the default */
static unsigned int kept_brightness(void)
{
	uint8_t level;

	if (g_settings->get(SETTING_BRIGHTNESS, &level, 1) != 1 ||
	    level < 1 || level > BRIGHTNESS_LEVELS)
		return BRIGHTNESS_DEFAULT;
	return level;
}

/* The brightness: the title, then a bar the display's width, filled to
 * the level. Up and down change it at once, OK keeps it, Back puts the
 * old one back; so does the display blanking, which goes back like the
 * list pages.
 */
class BrightnessPage : public Tdl::Page
{
public:
	BrightnessPage() : m_old(g_brightness) { }

protected:
	void draw()
	{
		Tdl::Display *d = disp();
		Tdl::Texter t(d, g_title_font);
		Tdl::coord_t w = d->get_width(), h = d->get_height();
		Tdl::coord_t rule_y = g_title_font->get_ascent() + g_title_font->get_descent();
		Tdl::coord_t bar_y = (rule_y + 1 + h - BRIGHTNESS_BAR_H) / 2;
		Tdl::coord_t inner_w = w - 2 * BRIGHTNESS_BAR_GAP;

		d->clear();
		t.moveto(0, g_title_font->get_ascent());
		t.write("Brightness");
		t.line(0, rule_y, w - 1, rule_y);
		t.rect(0, bar_y, w, BRIGHTNESS_BAR_H);
		t.fill_rect(BRIGHTNESS_BAR_GAP, bar_y + BRIGHTNESS_BAR_GAP,
			    inner_w * g_brightness / BRIGHTNESS_LEVELS,
			    BRIGHTNESS_BAR_H - 2 * BRIGHTNESS_BAR_GAP);
	}

	void blanked()
	{
		set_brightness(m_old);
		pop();
	}

	/* The key that wakes a blanked display does nothing else */
	bool event(const Tdl::event_t &ev)
	{
		switch (ev.type) {
		case UI_EV_PREV:
		case UI_EV_NEXT:
		case UI_EV_OK:
		case UI_EV_BACK:
			if (poke())
				return true;
			break;
		default:
			return Page::event(ev);
		}

		switch (ev.type) {
		case UI_EV_PREV:	/* up */
			if (g_brightness < BRIGHTNESS_LEVELS) {
				set_brightness(g_brightness + 1);
				refresh();
			}
			break;
		case UI_EV_NEXT:	/* down */
			if (g_brightness > 1) {
				set_brightness(g_brightness - 1);
				refresh();
			}
			break;
		case UI_EV_OK:
			keep();
			pop();
			break;
		case UI_EV_BACK:
			set_brightness(m_old);
			pop();
			break;
		}
		return true;
	}

private:
	void keep()
	{
		uint8_t level = g_brightness;
		int err = g_settings->set(SETTING_BRIGHTNESS, &level, 1);

		if (err != Tdl::ERR_OK)
			tlog_alert(LogSub_Sys, "settings: the brightness couldn't be kept (%d)",
				   err);
	}

	unsigned int	m_old;
};

/* How often the Info and LocalTalk pages read their values again */
#define INFO_REFRESH_MS		1000

/* Menu > LocalTalk: the mode and the cable setting, then what the Engine and the bridge
 * are doing
 */
class LocalTalkPage : public Tdl::ListPage
{
public:
	LocalTalkPage() : ListPage(g_title_font, g_font) { }

protected:
	const char *title() { return "LocalTalk"; }
	unsigned int item_count() { return 5; }
	const char *item(unsigned int i)
	{
		static const char *const STATES[] = { "Looking for the Mac", "Active" };
		const Lt::Engine *e = Lt::engine();
		const Net::UdpBridge *b = g_net->bridge();

		switch (i) {
		case 0:
			snprintf(m_item, sizeof(m_item), "Mode: %s",
				 Net::Manager::mode_name(g_net->mode()));
			return m_item;
		case 1:
			snprintf(m_item, sizeof(m_item), "Cable: %s",
				 Net::Manager::cable_name(g_net->cable()));
			return m_item;
		case 2:
			if (e->state() == Lt::Engine::State_Active)
				snprintf(m_item, sizeof(m_item), "%s, pair %c", STATES[1],
					 'A' + e->pair());
			else
				snprintf(m_item, sizeof(m_item), "%s", STATES[0]);
			return m_item;
		case 3:
			if (b && b->running())
				snprintf(m_item, sizeof(m_item), "Bridge: %lu out, %lu in",
					 (unsigned long)b->stats()->to_udp,
					 (unsigned long)b->stats()->to_cable);
			else if (g_net->ethertalk_on())
				snprintf(m_item, sizeof(m_item), "EtherTalk: %lu out, %lu in",
					 (unsigned long)g_net->nat()->stats()->to_eth,
					 (unsigned long)g_net->nat()->stats()->to_cable);
			else
				snprintf(m_item, sizeof(m_item), "Bridge: off");
			return m_item;
		default:
			return "Back";
		}
	}
	void selected(unsigned int i)
	{
		static const char *const MODES[] = {
			Net::Manager::mode_name(Net::Manager::Mode_Off),
			Net::Manager::mode_name(Net::Manager::Mode_LToUdp),
			Net::Manager::mode_name(Net::Manager::Mode_EtherTalk),
		};
		static const char *const CABLES[] = {
			Net::Manager::cable_name(Lt::Engine::Cable_Auto),
			Net::Manager::cable_name(Lt::Engine::Cable_Straight),
			Net::Manager::cable_name(Lt::Engine::Cable_Crossed),
		};

		switch (i) {
		case 0:
			(new Tdl::ListPageSelector(g_title_font, g_font, "Mode", MODES,
						   Net::Manager::Mode_Count, g_net->mode(), "Back",
						   this, UI_EV_LT_MODE))->push();
			break;
		case 1:
			(new Tdl::ListPageSelector(g_title_font, g_font, "Cable", CABLES, 3,
						   g_net->cable(), "Back", this,
						   UI_EV_LT_CABLE))->push();
			break;
		case 2:
		case 3:
			break;
		default:
			pop();
			break;
		}
	}

	/* The status lines follow the Engine and the bridge */
	void tick()
	{
		ListPage::tick();
		if (!m_next_read.reached())
			return;
		m_next_read = Tdl::TimeStamp::timeout_ms(INFO_REFRESH_MS);
		refresh();
	}

	bool event(const Tdl::event_t &ev)
	{
		uint32_t i = ev.data.u32;

		switch (ev.type) {
		case UI_EV_LT_MODE:
			if (i != Tdl::ListPageSelector::CANCELLED)
				g_net->set_mode((Net::Manager::Mode)i);
			refresh();
			return true;
		case UI_EV_LT_CABLE:
			if (i != Tdl::ListPageSelector::CANCELLED)
				g_net->set_cable((Lt::Engine::Cable)i);
			refresh();
			return true;
		}
		return ListPage::event(ev);
	}

private:
	Tdl::TimeStamp	m_next_read;
	char		m_item[48];
};

/* The box's own settings: the font, the brightness, the screen saver, a reboot, at
 * once, and a factory reset, asked Yes or No first, that erases every setting and
 * paired device
 */
class SettingsPage : public Tdl::ListPage
{
public:
	SettingsPage() : ListPage(g_title_font, g_font) { }

protected:
	/* Factory reset's question: No first, and selected */
	static constexpr const char *RESET_CHOICES[] = { "No", "Yes, erase all" };

	const char *title() { return "Settings"; }
	unsigned int item_count() { return 6; }
	const char *item(unsigned int i)
	{
		switch (i) {
		case 0:
			snprintf(m_item, sizeof(m_item), "Font: %s",
				 TEXT_FONTS[g_font_index].name);
			return m_item;
		case 1:
			snprintf(m_item, sizeof(m_item), "Brightness: %u", g_brightness);
			return m_item;
		case 2:
			snprintf(m_item, sizeof(m_item), "Screensaver: %s", SAVER_NAMES[g_saver]);
			return m_item;
		case 3:
			return "Reboot";
		case 4:
			return "Factory reset";
		default:
			return "Back";
		}
	}
	void selected(unsigned int i)
	{
		switch (i) {
		case 0:
			(new Tdl::ListPageSelector(g_title_font, g_font, "Font", g_font_names,
						   TEXT_FONT_COUNT, g_font_index, "Back",
						   this, UI_EV_FONT))->push();
			break;
		case 1:
			(new BrightnessPage())->push();
			break;
		case 2:
			(new Tdl::ListPageSelector(g_title_font, g_font, "Screensaver",
						   SAVER_NAMES, SAVER_COUNT, g_saver, "Back",
						   this, UI_EV_SAVER))->push();
			break;
		case 3:
			/* As the console's 'R': the box has no reset button */
			restart();
		case 4:
			(new Tdl::ListPageSelector(g_title_font, g_font, "Factory reset?",
						   RESET_CHOICES, 2, 2, nullptr,
						   this, UI_EV_FACTORY_RESET))->push();
			break;
		default:
			pop();
			break;
		}
	}

	/* The font or the screen saver chosen: in use at once, and kept. Yes to factory
	 * reset: erase the settings and Bluetooth's storage, and restart.
	 */
	bool event(const Tdl::event_t &ev)
	{
		if (ev.type == UI_EV_FACTORY_RESET) {
			if (ev.data.u32 == 1)
				factory_reset();
			return true;
		}
		if (ev.type == UI_EV_SAVER) {
			uint8_t saver = ev.data.u32;

			if (ev.data.u32 == Tdl::ListPageSelector::CANCELLED || saver == g_saver)
				return true;
			set_saver(saver);
			refresh();

			int err = g_settings->set(SETTING_SAVER, &saver, 1);

			if (err != Tdl::ERR_OK)
				tlog_alert(LogSub_Sys, "settings: the screen saver couldn't be kept (%d)",
					   err);
			return true;
		}
		if (ev.type != UI_EV_FONT)
			return ListPage::event(ev);

		uint32_t i = ev.data.u32;
		if (i == Tdl::ListPageSelector::CANCELLED || i == g_font_index)
			return true;
		choose_font(i);
		int err = g_settings->set(SETTING_FONT, TEXT_FONTS[i].name,
					  strlen(TEXT_FONTS[i].name));
		if (err != Tdl::ERR_OK)
			tlog_alert(LogSub_Sys, "settings: the font couldn't be kept (%d)", err);
		return true;
	}

private:
	char		m_item[32];
};


/* What TalkBox is and how it runs: its version, ADB's +5 V, the power TalkBox draws
 * from ADB, Wi-Fi: the network, the address, the signal, the MAC, and Bluetooth's
 * address. U6 measures that power, so the page shows N/A without U6, or when TalkBox
 * runs on the Pico's USB alone. The lines aren't selectable: Up and Down scroll them,
 * and OK or Back goes back.
 */
class InfoPage : public Tdl::ListPage
{
public:
	InfoPage() : ListPage(g_title_font, g_font, false)
	{
		read();
	}

protected:
	const char *title() { return "Info"; }
	unsigned int item_count() { return 8; }
	const char *item(unsigned int i)
	{
		const Wifi::Network *n = Wifi::current();
		const uint8_t *mac = Wifi::mac();
		uint32_t a = Wifi::address();

		switch (i) {
		case 3:
			snprintf(m_item, sizeof(m_item), "Wifi: %s", wifi_state_name());
			return m_item;
		case 4:
			snprintf(m_item, sizeof(m_item), "SSID: %s", n ? n->ssid : "-");
			return m_item;
		case 5:
			if (Wifi::state() == Wifi::State_Up)
				snprintf(m_item, sizeof(m_item), "IP: %lu.%lu.%lu.%lu, %d dBm",
					 (unsigned long)(a & 0xff), (unsigned long)(a >> 8 & 0xff),
					 (unsigned long)(a >> 16 & 0xff), (unsigned long)(a >> 24),
					 n ? n->rssi : 0);
			else
				snprintf(m_item, sizeof(m_item), "IP: -");
			return m_item;
		case 6:
			snprintf(m_item, sizeof(m_item), "MAC: %02x:%02x:%02x:%02x:%02x:%02x",
				 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
			return m_item;
		case 7: {
			uint8_t b[6];

			if (!Bt::address(b))
				return "BT: -";
			snprintf(m_item, sizeof(m_item), "BT: %02x:%02x:%02x:%02x:%02x:%02x",
				 b[0], b[1], b[2], b[3], b[4], b[5]);
			return m_item;
		}
		case 0:
			return "TalkBox " TALKBOX_VERSION;
		case 1:
			snprintf(m_item, sizeof(m_item), "ADB: %u.%02u V",
				 m_adb_mv / 1000, m_adb_mv % 1000 / 10);
			return m_item;
		default:
			if (!m_measured)
				return "Power: N/A";
			snprintf(m_item, sizeof(m_item), "Power: %lu.%02lu W, %lu mA",
				 (unsigned long)(m_mw / 1000), (unsigned long)(m_mw % 1000 / 10),
				 (unsigned long)(m_ua / 1000));
			return m_item;
		}
	}

	void tick()
	{
		ListPage::tick();
		if (!m_next_read.reached())
			return;
		read();
		refresh();
	}

private:
	/* Read ADB's +5 V, and U6 if TalkBox runs on ADB */
	void read()
	{
		int32_t shunt_uv;
		uint32_t bus_mv;

		m_next_read = Tdl::TimeStamp::timeout_ms(INFO_REFRESH_MS);
		m_adb_mv = g_power ? g_power->mv() : 0;
		m_measured = g_power_monitor && g_power && g_power->mac_on() &&
			     g_power_monitor->read_shunt_uv(&shunt_uv) == Tdl::ERR_OK &&
			     g_power_monitor->read_bus_mv(&bus_mv) == Tdl::ERR_OK;
		if (!m_measured)
			return;
		/* No current flows back into the Mac, so a reading below 0 is noise */
		if (shunt_uv < 0)
			shunt_uv = 0;
		m_ua = (uint32_t)shunt_uv * 1000 / POWER_SHUNT_MOHM;
		m_mw = (uint64_t)bus_mv * m_ua / 1000000;
	}

	Tdl::TimeStamp	m_next_read;
	unsigned int	m_adb_mv;
	bool		m_measured;
	uint32_t	m_ua;
	uint32_t	m_mw;
	char		m_item[48];
};

class MenuPage : public Tdl::ListPage
{
public:
	MenuPage() : ListPage(g_title_font, g_font) { }

protected:
	const char *title() { return "Menu"; }
	unsigned int item_count() { return 6; }
	const char *item(unsigned int i)
	{
		static const char *const items[] = { "Wifi", "Bluetooth", "LocalTalk", "Settings",
						      "Info", "Back" };
		return items[i];
	}
	void selected(unsigned int i)
	{
		switch (i) {
		case 0:
			wifi_page_new(g_title_font, g_font)->push();
			break;
		case 1:
			bt_page_new(g_title_font, g_font)->push();
			break;
		case 2:
			if (g_net)
				(new LocalTalkPage())->push();
			break;
		case 3:
			(new SettingsPage())->push();
			break;
		case 4:
			(new InfoPage())->push();
			break;
		default:
			pop();
			break;
		}
	}
};

class MainPage : public Tdl::Page
{
public:
	MainPage() : m_frames(0), m_arrows(false), m_arrows_x(0), m_arrows_y(0) { }

protected:
	void draw()
	{
		Tdl::Display *d = disp();
		Tdl::Texter t(d, g_title_font);
		Tdl::coord_t w = d->get_width(), h = d->get_height();
		Tdl::coord_t font_h = g_title_font->get_ascent() + g_title_font->get_descent();
		Tdl::coord_t split = w * MAIN_LEFT_PERCENT / 100;
		Wifi::State ws = Wifi::state();
		bool linked = ws == Wifi::State_NoAddress || ws == Wifi::State_Up;
		const Icon &wifi = *icon_wifi_bars[linked ? Wifi::bars() : 3];

		/* The title line: as tall as the font or the Wi-Fi icon,
		 * whichever is taller, both vertically centred in it, with
		 * the rule a line below
		 */
		Tdl::coord_t title_h = font_h > wifi.height ? font_h : wifi.height;
		Tdl::coord_t rule_y = title_h + 1;

		d->clear();
		t.moveto(0, (title_h - font_h) / 2 + g_title_font->get_ascent());
		t.write("TalkBox " TALKBOX_VERSION);

		/* The Wi-Fi signal, top right: one bar more than bars() while
		 * TalkBox has joined a network, else four bars crossed out
		 */
		draw_icon(t, w - wifi.width - 1, (title_h - wifi.height) / 2, wifi, !linked);
		m_arrows_x = w - wifi.width - 1 - icon_activity.width;
		m_arrows_y = (title_h - icon_activity.height) / 2;
		if (m_arrows)
			draw_icon(t, m_arrows_x, m_arrows_y, icon_activity);

		t.line(0, rule_y, w - 1, rule_y);
		t.line(split, rule_y + 2, split, h - 1);

		/* What the box does: the keyboard and mouse on the left,
		 * LocalTalk on the right, centred between the rule and the
		 * room kept at the bottom. The keyboard and mouse are
		 * crossed while none is connected, LocalTalk while its mode
		 * is off or Wi-Fi is.
		 */
		Tdl::coord_t cy = (rule_y + 2 + h - MAIN_BOTTOM_SPACE) / 2;
		Tdl::coord_t kx = MAIN_KEYBOARD_X;
		Tdl::coord_t mx = kx + icon_keyboard.width;

		/* The keyboard near the left edge, the mouse centred in
		 * what is left of the left part
		 */
		mx += (split - mx - icon_mouse.width) / 2;
		draw_device(t, kx, cy, h, icon_keyboard, HidDevice::ROLE_KEYBOARD);
		draw_device(t, mx, cy, h, icon_mouse, HidDevice::ROLE_MOUSE);

		Tdl::coord_t x = split + 1 + (w - split - 1 - icon_localtalk.width) / 2;
		Net::Manager::Mode mode = g_net ? g_net->mode() : Net::Manager::Mode_Off;

		draw_icon(t, x, cy - icon_localtalk.height / 2, icon_localtalk,
			  mode == Net::Manager::Mode_Off || ws == Wifi::State_Off);
		draw_mode_label(t, x + icon_localtalk.width / 2, h, mode);
	}

	/* Write the mode's label under the LocalTalk icon, centred on cx in
	 * the room kept at the bottom. The label is "UDP" for the LToUDP
	 * bridge and "ETH" for EtherTalk, and there is none while it's off.
	 */
	void draw_mode_label(Tdl::Texter &t, Tdl::coord_t cx, Tdl::coord_t h,
			     Net::Manager::Mode mode)
	{
		const char *label;
		Tdl::coord_t label_h = g_label_font->get_ascent() + g_label_font->get_descent();

		switch (mode) {
		case Net::Manager::Mode_LToUdp:
			label = "UDP";
			break;
		case Net::Manager::Mode_EtherTalk:
			label = "ETH";
			break;
		default:
			return;
		}
		t.set_font(g_label_font);
		t.moveto(cx - g_label_font->get_text_width(label) / 2,
			 h - MAIN_BOTTOM_SPACE + (MAIN_BOTTOM_SPACE - label_h) / 2 +
			 g_label_font->get_ascent());
		t.write(label);
	}

	/* Every MAIN_ACTIVITY_MS, show the activity arrows if frames went
	 * through the box since the last look and they were hidden, else
	 * hide them. Only the arrows change, so send only them to the
	 * display.
	 */
	void tick()
	{
		if (!m_next_look.reached())
			return;
		m_next_look = Tdl::TimeStamp::timeout_ms(MAIN_ACTIVITY_MS);

		uint32_t frames = frames_through();
		bool arrows = frames != m_frames && !m_arrows;

		m_frames = frames;
		if (arrows != m_arrows) {
			Tdl::Rect r(m_arrows_x, m_arrows_y, icon_activity.width,
				    icon_activity.height);

			m_arrows = arrows;
			refresh(&r);
		}
	}

	/* Return the count of LocalTalk frames the LToUDP bridge and the
	 * NAT have passed, either way
	 */
	static uint32_t frames_through()
	{
		if (!g_net)
			return 0;

		const Net::UdpBridge::Stats *b = g_net->bridge()->stats();
		const At::Nat::Stats *n = g_net->nat()->stats();

		return b->to_udp + b->to_cable + n->to_eth + n->to_cable;
	}

	/* The keyboard or the mouse at x, centred on cy, crossed while
	 * none is connected. Under it, centred in the room kept at the
	 * bottom, the Bluetooth logo and the USB trident, side by side,
	 * for the buses it is connected on.
	 */
	void draw_device(Tdl::Pen &t, Tdl::coord_t x, Tdl::coord_t cy, Tdl::coord_t h,
			 const Icon &icon, HidDevice::Role role)
	{
		bool bt = HidManager::count(HidDevice::BUS_BT, role);
		bool usb = HidManager::count(HidDevice::BUS_USB, role);
		bool any = bt || usb || HidManager::count(HidDevice::BUS_SIM, role);
		Tdl::coord_t bw = (bt ? icon_bluetooth.width : 0) + (usb ? icon_usb.width : 0) +
				  (bt && usb ? MAIN_BADGE_GAP : 0);
		Tdl::coord_t bx = x + (icon.width - bw) / 2;
		Tdl::coord_t by = h - MAIN_BOTTOM_SPACE;

		draw_icon(t, x, cy - icon.height / 2, icon, !any);
		if (bt) {
			draw_icon(t, bx, by + (MAIN_BOTTOM_SPACE - icon_bluetooth.height) / 2,
				  icon_bluetooth);
			bx += icon_bluetooth.width + MAIN_BADGE_GAP;
		}
		if (usb)
			draw_icon(t, bx, by + (MAIN_BOTTOM_SPACE - icon_usb.height) / 2, icon_usb);
	}

	/* Any button opens the menu, except the one that wakes the display.
	 * A device coming or going redraws the keyboard and mouse.
	 */
	bool event(const Tdl::event_t &ev)
	{
		switch (ev.type) {
		case UI_EV_PREV:
		case UI_EV_NEXT:
		case UI_EV_OK:
		case UI_EV_BACK:
			if (poke())
				return true;
			(new MenuPage())->push();
			return true;
		case HID_EV_DEVICES:
		case WIFI_EV_STATE:
		case WIFI_EV_SIGNAL:
			refresh();
			return true;
		}
		return Page::event(ev);
	}

private:
	Tdl::TimeStamp	m_next_look;	/* when tick() looks for traffic next */
	uint32_t	m_frames;	/* frames_through() at the last look */
	bool		m_arrows;	/* the activity arrows shown */
	Tdl::coord_t	m_arrows_x;	/* where draw() puts them */
	Tdl::coord_t	m_arrows_y;
};

/* Keys on the serial console as buttons: arrows, space or Enter (CR)
 * for OK, backspace for Back
 */
class SerialKeys : public Tdl::Poller
{
public:
	SerialKeys(Tdl::EventReceiver *target) : m_emitter(target) { }

protected:
	void poll()
	{
		uint32_t ev = key();

		if (ev)
			m_emitter.emit(ev);
	}

private:
	uint32_t key()
	{
		int c = getchar_timeout_us(0);

		if (c == PICO_ERROR_TIMEOUT)
			return 0;
		switch (m_esc_phase) {
		case 0:
			switch (c) {
			case 27:
				m_esc_phase = 1;
				break;
			case ' ':
			case '\r':	/* Enter */
				return UI_EV_OK;
			case 'p':	/* the power key: adb_power.h */
				if (g_power_key)
					g_power_key();
				break;
			case '!':	/* core1_guard.h's test */
				if (g_fault_test)
					g_fault_test();
				break;
			case 'i':	/* TEMPORARY: net/appletalk/nat.h */
				if (g_at_info_filter)
					g_at_info_filter();
				break;
			case '1':	/* Need a decision on UI: log_subsystems.h */
			case '2':
			case '3':
				log_set_all((Tdl::Log::Level)(c - '0'));
				break;
			case 'R':	/* reboot, as the box has no reset button */
				restart();
			case 'r':	/* Need a decision on UI: the radio, net/wifi.h */
				Wifi::radio_report();
				break;
			case '-':	/* Need a decision on UI: the transmit power, net/wifi.h */
				Wifi::radio_power_step(-8);
				break;
			case '+':
				Wifi::radio_power_step(8);
				break;
			case '=':
				Wifi::radio_power_step(0);
				break;
			case 0x7f:
			case 0x08:
				return UI_EV_BACK;
			}
			break;
		case 1:
			m_ebuf = c;
			m_esc_phase = 2;
			break;
		case 2:
			m_esc_phase = 0;
			if (m_ebuf != '[' && m_ebuf != '0')
				break;
			switch(c) {
			case 'A':	/* Up arrow */
			case 'D':	/* Left arrow */
				return UI_EV_PREV;
			case 'B':	/* Down arrow */
			case 'C':	/* Right arrow */
				return UI_EV_NEXT;
			}
		}
		return 0;
	}

	Tdl::EventEmitter m_emitter;
	unsigned int	m_esc_phase = 0;
	char		m_ebuf = 0;
};

/* What no page handled ends here */
class AppEvents : public Tdl::EventReceiver
{
public:
	bool event(const Tdl::event_t &ev)
	{
		switch (ev.type) {
		/* Only the EditPage takes the releases and the long presses. Every other
		 * page takes a long OK or a long Back as Back.
		 */
		case UI_EV_PREV_UP:
		case UI_EV_NEXT_UP:
			return true;
		case UI_EV_OK_LONG:
		case UI_EV_BACK_LONG: {
			Tdl::event_t back = ev;

			back.type = UI_EV_BACK;
			return g_stack->event(back);
		}
		}
		/* Bluetooth, Wi-Fi and the HID manager tell whoever is on top; most pages
		 * don't care
		 */
		if (EV_CLASS(ev.type) == EV_CLASS_BT || EV_CLASS(ev.type) == EV_CLASS_WIFI ||
		    EV_CLASS(ev.type) == EV_CLASS_HID)
			return false;
		tlog_debug(LogSub_Ui, "Event %lu:%lu not handled", (unsigned long)EV_CLASS(ev.type),
			   (unsigned long)(ev.type & 0xffff));
		return false;
	}
};

void init_ui(Tdl::Display *disp, Tdl::KVStore *settings)
{
	g_disp = disp;
	g_settings = settings;
	for (unsigned int i = 0; i < TEXT_FONT_COUNT; i++)
		g_font_names[i] = TEXT_FONTS[i].name;
	g_title_font = new Tdl::AdafruitFont(&TITLE_FONT);
	g_label_font = new Tdl::AdafruitFont(&LABEL_FONT);
	choose_font(kept_font());

	g_stack = new Tdl::PageStack(g_disp, SAVER_S, new AppEvents());
	g_stack->attach();
	g_brightness = kept_brightness();
	set_saver(kept_saver());
	Bt::set_event_target(g_stack);
	Wifi::set_event_target(g_stack);
	HidManager::set_event_target(g_stack);
	(new SerialKeys(g_stack))->attach();
	Tdl::ListPage::set_events(UI_EV_PREV, UI_EV_NEXT, UI_EV_OK, UI_EV_BACK);
	Tdl::EditPage::set_events(UI_EV_PREV, UI_EV_NEXT, UI_EV_PREV_UP, UI_EV_NEXT_UP, UI_EV_OK,
				  UI_EV_OK_LONG, UI_EV_BACK, UI_EV_BACK_LONG);
	(new MainPage())->push();
}

Tdl::EventReceiver *ui_events(void)
{
	return g_stack;
}

void ui_set_power_key(void (*fn)(void))
{
	g_power_key = fn;
}

void ui_set_power(const Adb::Power *power, Tdl::INA226 *monitor)
{
	g_power = power;
	g_power_monitor = monitor;
}

void ui_set_fault_test(void (*fn)(void))
{
	g_fault_test = fn;
}

void ui_set_at_info_filter(void (*fn)(void))
{
	g_at_info_filter = fn;
}

void ui_set_net(Net::Manager *net)
{
	g_net = net;
}

/* The bomb's screen: the bomb top left, the apology beside it, the
 * message under them, how to restart at the bottom
 */
#define PANIC_MARGIN		2
#define PANIC_TEXT_X		(PANIC_MARGIN + 21 + 5)
#define PANIC_MSG_LINES		3

/* The first n characters' width */
static Tdl::coord_t text_width(Tdl::Font *font, const char *text, size_t n)
{
	Tdl::coord_t w = 0;

	for (size_t i = 0; i < n; i++) {
		const Tdl::Glyph *g = font->get_glyph((unsigned char)text[i]);
		if (g)
			w += g->get_metrics().advance;
	}
	return w;
}

/* text from (x, y), its top, in lines of width at most, broken between
 * words (inside a word too long for a line); max_lines at most
 */
static void write_wrapped(Tdl::Texter *t, Tdl::Font *font, Tdl::coord_t x, Tdl::coord_t y,
			  Tdl::coord_t width, const char *text, unsigned int max_lines)
{
	char line[64];

	for (unsigned int n = 0; n < max_lines; n++) {
		while (*text == ' ')
			text++;
		if (!*text)
			return;

		size_t fit = 0, end = 0;
		for (;;) {
			while (text[end] && text[end] != ' ')
				end++;
			if (end >= sizeof(line) || text_width(font, text, end) > width)
				break;
			fit = end;
			if (!text[end])
				break;
			end++;
		}
		if (!fit) {
			fit = 1;
			while (text[fit] && fit + 1 < sizeof(line) &&
			       text_width(font, text, fit + 1) <= width)
				fit++;
		}
		memcpy(line, text, fit);
		line[fit] = 0;
		t->moveto(x, y + n * font->get_line_spacing() + font->get_ascent());
		t->write(line);
		text += fit;
	}
}

void ui_panic(const char *msg)
{
	if (!g_disp)
		return;

	Tdl::Display *d = g_disp;
	Tdl::Texter t(d, g_font);
	Tdl::coord_t w = d->get_width(), h = d->get_height();
	Tdl::coord_t line_h = g_font->get_line_spacing();
	Tdl::coord_t msg_y = PANIC_MARGIN + icon_bomb.height + 1;

	d->display_enable(true);
	d->clear();
	draw_icon(t, PANIC_MARGIN, PANIC_MARGIN, icon_bomb);
	write_wrapped(&t, g_font, PANIC_TEXT_X, PANIC_MARGIN, w - PANIC_TEXT_X,
		      "Sorry, a system error occurred.", 2);
	write_wrapped(&t, g_font, 0, msg_y, w, msg, PANIC_MSG_LINES);
	write_wrapped(&t, g_font, 0, h - line_h, w, "Prev+Next+Back: restart", 1);
	d->refresh();
}

