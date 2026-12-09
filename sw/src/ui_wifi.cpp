/*
 * The Wi-Fi pages. As the Bluetooth ones, they keep no copies of the
 * networks: they read them from net/wifi.h when they draw, and redraw on the
 * Wi-Fi events. Text is built in buffers shared by all the pages, as
 * only the top page draws.
 */
#include <stdio.h>
#include <string.h>

#include "tdl_common.h"
#include "tdl_page.h"
#include "tdl_list_page.h"
#include "tdl_edit_page.h"

#include "events.h"
#include "net/wifi.h"
#include "icons.h"
#include "ui_wifi.h"

/* How long each frame of the scanning spinner shows */
#define SPINNER_MS	250

/* The fonts all the module's pages use: WifiPage, under the others, takes new ones
 * for them (set_fonts())
 */
static Tdl::Font	*s_title_font;
static Tdl::Font	*s_item_font;

/* An item or a line, built for the page on top */
static char		s_line[64];

/* What the editors fill, for the join they lead to */
static char		s_ssid[Wifi::SSID_MAX + 1];
static char		s_key[Wifi::KEY_MAX + 1];

/* The network s_key was last typed for: asking for its key again starts from it, so a
 * typo needs no retyping. Only a join that works saves the key (net/wifi.h).
 */
static char		s_key_ssid[Wifi::SSID_MAX + 1];

static const char *const SECURITY_NAMES[] = { "Open", "WPA2 or WPA3" };

const char *wifi_state_name(void)
{
	switch (Wifi::state()) {
	case Wifi::State_Off:
		return "Off";
	case Wifi::State_Idle:
		return "Not joined";
	case Wifi::State_Joining:
		return "Joining";
	case Wifi::State_NoAddress:
		return "Getting an address";
	case Wifi::State_Up:
		return "Connected";
	case Wifi::State_Failed:
		return "Failed";
	}
	return "";
}

/* An address, in network order, as a.b.c.d in s_line */
static const char *address_text(uint32_t a)
{
	snprintf(s_line, sizeof(s_line), "%lu.%lu.%lu.%lu", (unsigned long)(a & 0xff),
		 (unsigned long)(a >> 8 & 0xff), (unsigned long)(a >> 16 & 0xff),
		 (unsigned long)(a >> 24));
	return s_line;
}

/* Write a line of h pixels at *y, and move *y down past it */
static void line(Tdl::Texter *t, Tdl::coord_t *y, Tdl::coord_t h, const char *text)
{
	t->moveto(0, *y + h - 1);
	t->write(text);
	*y += h;
}

/* Joining a network, and how it goes: joining, getting an address, then the address
 * or what went wrong. OK or Back goes back; the join goes on.
 */
class JoinPage : public Tdl::Page
{
public:
	JoinPage() { }

protected:
	void draw()
	{
		Tdl::Display *d = disp();
		Tdl::Texter t(d, s_title_font);
		Tdl::coord_t title_h = s_title_font->get_ascent() + s_title_font->get_descent();
		Tdl::coord_t line_h = s_item_font->get_ascent() + s_item_font->get_descent();
		Tdl::coord_t y = title_h + 2;
		const Wifi::Network *n = Wifi::current();

		d->clear();
		t.moveto(0, s_title_font->get_ascent());
		t.write("Wifi");
		t.line(0, title_h, d->get_width() - 1, title_h);

		t.set_font(s_item_font);
		if (n)
			line(&t, &y, line_h, n->ssid);
		switch (Wifi::state()) {
		case Wifi::State_Off:
			line(&t, &y, line_h, "Wifi is off");
			break;
		case Wifi::State_Idle:
			line(&t, &y, line_h, "Not joined");
			break;
		case Wifi::State_Joining:
			line(&t, &y, line_h, "Joining...");
			break;
		case Wifi::State_NoAddress:
			line(&t, &y, line_h, "Getting an address...");
			break;
		case Wifi::State_Up:
			line(&t, &y, line_h, "Connected");
			line(&t, &y, line_h, address_text(Wifi::address()));
			break;
		case Wifi::State_Failed:
			line(&t, &y, line_h, "Failed:");
			line(&t, &y, line_h, Wifi::error());
			break;
		}
	}

	/* The display stays on while the join goes on */
	void tick()
	{
		Wifi::State s = Wifi::state();

		if (s == Wifi::State_Joining || s == Wifi::State_NoAddress)
			poke();
	}

	void blanked()
	{
		pop();
	}

	bool event(const Tdl::event_t &ev)
	{
		switch (ev.type) {
		case WIFI_EV_STATE:
			refresh();
			return true;
		case UI_EV_PREV:
		case UI_EV_NEXT:
			poke();
			return true;
		case UI_EV_OK:
		case UI_EV_BACK:
			if (poke())
				return true;
			pop();
			return true;
		}
		return Page::event(ev);
	}
};

/* Ask for the key of s_ssid, then join it. target gets UI_EV_WIFI_KEY. */
static void ask_key(Tdl::EventReceiver *target)
{
	if (strcmp(s_key_ssid, s_ssid))
		s_key[0] = 0;
	(new Tdl::EditPage(s_title_font, s_item_font, "Key", s_ssid, s_key, Wifi::KEY_MAX,
			   target, UI_EV_WIFI_KEY))->push();
}

/* Join s_ssid with s_key, and show how it goes */
static void join(Wifi::Security security)
{
	if (security == Wifi::Security_Secured)
		strcpy(s_key_ssid, s_ssid);
	Wifi::join(s_ssid, s_key, security);
	(new JoinPage())->push();
}

/* The index of ssid in the saved list, or -1 */
static int known_index(const char *ssid)
{
	const Wifi::Network *n;

	for (unsigned int i = 0; (n = Wifi::known_info(i)); i++)
		if (!strcmp(n->ssid, ssid))
			return i;
	return -1;
}

/* Join s_ssid again: a saved network with its saved key, an open one at once, and a
 * secured one after asking for its key, from the last one typed. target gets
 * UI_EV_WIFI_KEY.
 */
static void join_again(Wifi::Security security, Tdl::EventReceiver *target)
{
	int k = known_index(s_ssid);

	if (k >= 0) {
		Wifi::join_known(k);
		(new JoinPage())->push();
	} else if (security == Wifi::Security_Open) {
		s_key[0] = 0;
		join(Wifi::Security_Open);
	} else {
		ask_key(target);
	}
}

/* Join or forget a saved network, after asking. The page keeps its SSID, as forgetting
 * moves the list.
 */
class SavedNetworkPage : public Tdl::ListPage
{
public:
	SavedNetworkPage(const char *ssid)
		: ListPage(s_title_font, s_item_font), m_asking(false)
	{
		strcpy(m_ssid, ssid);
	}

protected:
	const char *title() { return m_ssid; }
	const char *subtitle() { return m_asking ? "Forget it?" : nullptr; }
	unsigned int item_count() { return m_asking ? 2 : 3; }
	const char *item(unsigned int i)
	{
		static const char *const ITEMS[] = { "Join", "Forget", "Back" };
		static const char *const ASK[] = { "No", "Yes" };

		return m_asking ? ASK[i] : ITEMS[i];
	}
	void selected(unsigned int i)
	{
		int k = index();

		if (m_asking) {
			if (i == 1 && k >= 0)
				Wifi::forget(k);
			m_asking = false;
			set_selection(0);
			refresh();
			return;
		}
		if (i == 0 && k >= 0) {
			Wifi::join_known(k);
			(new JoinPage())->push();
		} else if (i == 1) {
			m_asking = true;
			set_selection(0);
			refresh();
		} else {
			pop();
		}
	}

	bool event(const Tdl::event_t &ev)
	{
		if (ev.type == WIFI_EV_KNOWN) {
			/* Forgotten: nothing left to show */
			if (index() < 0) {
				pop();
				return true;
			}
			refresh();
			return true;
		}
		return ListPage::event(ev);
	}

private:
	int index()
	{
		const Wifi::Network *n;

		for (unsigned int i = 0; (n = Wifi::known_info(i)); i++)
			if (!strcmp(n->ssid, m_ssid))
				return i;
		return -1;
	}

	char	m_ssid[Wifi::SSID_MAX + 1];
	bool	m_asking;
};

class SavedPage : public Tdl::ListPage
{
public:
	SavedPage() : ListPage(s_title_font, s_item_font) { }

protected:
	const char *title() { return "Saved"; }
	const char *subtitle() { return Wifi::known_count() ? nullptr : "No saved networks"; }
	unsigned int item_count() { return Wifi::known_count() + 1; }
	const char *item(unsigned int i)
	{
		const Wifi::Network *n = Wifi::known_info(i);

		return n ? n->ssid : "Back";
	}
	void selected(unsigned int i)
	{
		const Wifi::Network *n = Wifi::known_info(i);

		if (n)
			(new SavedNetworkPage(n->ssid))->push();
		else
			pop();
	}

	bool event(const Tdl::event_t &ev)
	{
		if (ev.type == WIFI_EV_KNOWN) {
			refresh();
			return true;
		}
		return ListPage::event(ev);
	}
};

/* The scan, live: each network with its bars, '*' if it needs a key, and "(saved)" if
 * it is saved. Choosing an open or a saved network joins it at once; a secured one
 * asks for its key first. While it scans, a spinner turns at the right of the title.
 * "Other..." asks for a network that the scan doesn't show: its SSID, then open or
 * secured, then the key if it needs one.
 */
class ScanWifiPage : public Tdl::ListPage
{
public:
	ScanWifiPage() : ListPage(s_title_font, s_item_font), m_frame(0), m_security(0)
	{
		Wifi::scan_start();
		m_next_frame = Tdl::TimeStamp::timeout_ms(SPINNER_MS);
	}

	~ScanWifiPage()
	{
		Wifi::scan_stop();
	}

protected:
	const char *title() { return "Networks"; }

	void draw()
	{
		ListPage::draw();
		if (!Wifi::scanning())
			return;

		const Icon &icon = *icon_spinner[m_frame];
		Tdl::Display *d = disp();
		Tdl::Pen pen(d);
		Tdl::coord_t title_h = s_title_font->get_ascent() + s_title_font->get_descent();

		draw_icon(pen, d->get_width() - icon.width - 1, (title_h - icon.height) / 2, icon);
	}

	void tick()
	{
		ListPage::tick();
		if (!Wifi::scanning() || !m_next_frame.reached())
			return;
		m_frame = (m_frame + 1) % 4;
		m_next_frame = Tdl::TimeStamp::timeout_ms(SPINNER_MS);
		refresh();
	}

	/* The networks, "Other...", then "Scan again" once the scan has stopped, then Back */
	unsigned int item_count() { return Wifi::found_count() + (Wifi::scanning() ? 2 : 3); }
	const char *item(unsigned int i)
	{
		static const char *const BARS[] = { "|   ", "||  ", "||| ", "||||" };
		unsigned int n = Wifi::found_count();

		if (i < n) {
			const Wifi::Network *net = Wifi::found_info(i);

			snprintf(s_line, sizeof(s_line), "%s %s%s%s",
				 BARS[Wifi::bars_for(net->rssi)],
				 net->ssid, net->security == Wifi::Security_Secured ? " *" : "",
				 net->known ? " (saved)" : "");
			return s_line;
		}
		if (i == n)
			return "Other...";
		if (i == n + 1 && !Wifi::scanning())
			return "Scan again";
		return "Back";
	}
	void selected(unsigned int i)
	{
		unsigned int n = Wifi::found_count();

		if (i < n) {
			const Wifi::Network *net = Wifi::found_info(i);

			strcpy(s_ssid, net->ssid);
			m_security = net->security;
			join_again(net->security, this);
		} else if (i == n) {
			s_ssid[0] = 0;
			(new Tdl::EditPage(s_title_font, s_item_font, "Other network", "SSID",
					   s_ssid, Wifi::SSID_MAX, this, UI_EV_WIFI_SSID))->push();
		} else if (i == n + 1 && !Wifi::scanning()) {
			Wifi::scan_start();
			m_next_frame = Tdl::TimeStamp::timeout_ms(SPINNER_MS);
			set_selection(0);
		} else {
			pop();
		}
	}

	bool event(const Tdl::event_t &ev)
	{
		switch (ev.type) {
		case WIFI_EV_FOUND_NEW:
		case WIFI_EV_FOUND_UPDATE:
		case WIFI_EV_SCAN_DONE:
		case WIFI_EV_KNOWN:
			refresh();
			return true;
		case UI_EV_WIFI_SSID:
			if (ev.data.u32 == Tdl::EditPage::CONFIRMED && s_ssid[0])
				(new Tdl::ListPageSelector(s_title_font, s_item_font, s_ssid,
							   SECURITY_NAMES, 2, 1, "Back", this,
							   UI_EV_WIFI_SECURITY))->push();
			return true;
		case UI_EV_WIFI_SECURITY:
			if (ev.data.u32 == Tdl::ListPageSelector::CANCELLED)
				return true;
			m_security = ev.data.u32;
			if (m_security == Wifi::Security_Open) {
				s_key[0] = 0;
				join(Wifi::Security_Open);
			} else {
				ask_key(this);
			}
			return true;
		case UI_EV_WIFI_KEY:
			if (ev.data.u32 == Tdl::EditPage::CONFIRMED)
				join((Wifi::Security)m_security);
			return true;
		}
		return ListPage::event(ev);
	}

private:
	unsigned int	m_frame;
	Tdl::TimeStamp	m_next_frame;
	unsigned int	m_security;
};

/* The networks in range, and the saved ones */
class SetupPage : public Tdl::ListPage
{
public:
	SetupPage() : ListPage(s_title_font, s_item_font) { }

protected:
	const char *title() { return "Setup"; }
	unsigned int item_count() { return 3; }
	const char *item(unsigned int i)
	{
		static const char *const ITEMS[] = { "Networks", "Saved", "Back" };

		return ITEMS[i];
	}
	void selected(unsigned int i)
	{
		switch (i) {
		case 0:
			(new ScanWifiPage())->push();
			break;
		case 1:
			(new SavedPage())->push();
			break;
		default:
			pop();
			break;
		}
	}
};

/* Menu > Wifi: on or off, the state and the network, Setup, the country, power save,
 * Favor Wifi and aggregation. After a failure, "Try again" joins the network again. Until a
 * country is chosen, Setup asks for one first.
 */
class WifiPage : public Tdl::ListPage
{
public:
	WifiPage() : ListPage(s_title_font, s_item_font), m_security(0), m_then_setup(false) { }

protected:
	void set_fonts(Tdl::Font *title_font, Tdl::Font *item_font)
	{
		ListPage::set_fonts(title_font, item_font);
		if (title_font)
			s_title_font = title_font;
		if (item_font)
			s_item_font = item_font;
	}

	const char *title() { return "Wifi"; }

	/* On: Turn off, the state, "Try again" after a failure, Setup, the country, power
	 * save, Favor Wifi, aggregation, Back. Off: Turn on, the country, power save,
	 * Favor Wifi, aggregation, Back.
	 */
	enum Item {
		Item_OnOff, Item_State, Item_Retry, Item_Setup, Item_Country, Item_PowerSave,
		Item_FavorWifi, Item_Aggregation, Item_Back
	};

	static bool can_retry()
	{
		return Wifi::state() == Wifi::State_Failed && Wifi::current();
	}

	Item which(unsigned int i)
	{
		if (!Wifi::enabled())
			return OFF[i];
		return can_retry() ? FAILED[i] : ON[i];
	}

	unsigned int item_count()
	{
		if (!Wifi::enabled())
			return sizeof(OFF) / sizeof(OFF[0]);
		return can_retry() ? sizeof(FAILED) / sizeof(FAILED[0]) : sizeof(ON) / sizeof(ON[0]);
	}
	const char *item(unsigned int i)
	{
		const Wifi::Network *n = Wifi::current();

		switch (which(i)) {
		case Item_OnOff:
			return Wifi::enabled() ? "Turn off" : "Turn on";
		case Item_State:
			if (n && Wifi::state() != Wifi::State_Idle)
				snprintf(s_line, sizeof(s_line), "%s: %s", wifi_state_name(),
					 n->ssid);
			else
				snprintf(s_line, sizeof(s_line), "%s", wifi_state_name());
			return s_line;
		case Item_Retry:
			return "Try again";
		case Item_Setup:
			return "Setup";
		case Item_Country: {
			unsigned int c = Wifi::country();

			snprintf(s_line, sizeof(s_line), "Country: %s",
				 c == Wifi::COUNTRY_NONE ? "not set" : Wifi::country_names()[c]);
			return s_line;
		}
		case Item_PowerSave:
			return Wifi::power_save() ? "Power save: on" : "Power save: off";
		case Item_FavorWifi:
			return Wifi::favor_wifi() ? "Favor Wifi: on" : "Favor Wifi: off";
		case Item_Aggregation:
			return Wifi::aggregation() ? "Aggregation: on" : "Aggregation: off";
		default:
			return "Back";
		}
	}
	void selected(unsigned int i)
	{
		switch (which(i)) {
		case Item_OnOff:
			Wifi::set_enabled(!Wifi::enabled());
			set_selection(0);
			refresh();
			break;
		case Item_State:
			(new JoinPage())->push();
			break;
		case Item_Retry: {
			const Wifi::Network *n = Wifi::current();

			strcpy(s_ssid, n->ssid);
			m_security = n->security;
			join_again(n->security, this);
			break;
		}
		case Item_Setup:
			if (Wifi::country() == Wifi::COUNTRY_NONE)
				choose_country(true);
			else
				(new SetupPage())->push();
			break;
		case Item_Country:
			choose_country(false);
			break;
		case Item_PowerSave:
			Wifi::set_power_save(!Wifi::power_save());
			refresh();
			break;
		case Item_FavorWifi:
			Wifi::set_favor_wifi(!Wifi::favor_wifi());
			refresh();
			break;
		case Item_Aggregation:
			Wifi::set_aggregation(!Wifi::aggregation());
			refresh();
			break;
		default:
			pop();
			break;
		}
	}

	bool event(const Tdl::event_t &ev)
	{
		switch (ev.type) {
		case WIFI_EV_STATE:
			refresh();
			return true;
		case UI_EV_WIFI_KEY:
			if (ev.data.u32 == Tdl::EditPage::CONFIRMED)
				join((Wifi::Security)m_security);
			return true;
		case UI_EV_WIFI_COUNTRY:
			if (ev.data.u32 == Tdl::ListPageSelector::CANCELLED)
				return true;
			Wifi::set_country(ev.data.u32);
			refresh();
			if (m_then_setup)
				(new SetupPage())->push();
			return true;
		}
		return ListPage::event(ev);
	}

private:
	static constexpr Item ON[] = {
		Item_OnOff, Item_State, Item_Setup, Item_Country, Item_PowerSave,
		Item_FavorWifi, Item_Aggregation, Item_Back
	};
	static constexpr Item FAILED[] = {
		Item_OnOff, Item_State, Item_Retry, Item_Setup, Item_Country, Item_PowerSave,
		Item_FavorWifi, Item_Aggregation, Item_Back
	};
	static constexpr Item OFF[] = {
		Item_OnOff, Item_Country, Item_PowerSave, Item_FavorWifi, Item_Aggregation,
		Item_Back
	};

	/* Open the list of countries. Once one is chosen, go on to Setup if then_setup. */
	void choose_country(bool then_setup)
	{
		m_then_setup = then_setup;
		(new Tdl::ListPageSelector(s_title_font, s_item_font, "Country",
					   Wifi::country_names(), Wifi::country_count(),
					   Wifi::country(), "Back", this, UI_EV_WIFI_COUNTRY))->push();
	}

	unsigned int	m_security;
	bool		m_then_setup;
};

Tdl::Page *wifi_page_new(Tdl::Font *title_font, Tdl::Font *item_font)
{
	s_title_font = title_font;
	s_item_font = item_font;
	return new WifiPage();
}
