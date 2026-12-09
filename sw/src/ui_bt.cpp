/*
 * The Bluetooth pages. They keep no copies: they read the devices from
 * bt.h when they draw, and redraw on the Bluetooth events. Text is built
 * in buffers shared by all the pages, as only the top page draws.
 */
#include <stdio.h>
#include <string.h>

#include "tdl_common.h"
#include "tdl_page.h"
#include "tdl_list_page.h"

#include "events.h"
#include "bt.h"
#include "icons.h"
#include "ui_bt.h"

/* How long each frame of the scanning spinner shows */
#define SPINNER_MS	250

/* The fonts all the module's pages use: BluetoothPage, under the others,
 * takes new ones for them (set_fonts())
 */
static Tdl::Font	*s_title_font;
static Tdl::Font	*s_item_font;

/* A title or subtitle, and a device's address as its name while the name
 * isn't known
 */
static char		s_title[48];
static char		s_addr[18];

static const char *dev_name(const Bt::Device *dev)
{
	const uint8_t *b = dev->addr.bytes;

	if (dev->name[0])
		return dev->name;
	snprintf(s_addr, sizeof(s_addr), "%02x:%02x:%02x:%02x:%02x:%02x",
		 b[0], b[1], b[2], b[3], b[4], b[5]);
	return s_addr;
}

/* A device's dot in the Bluetooth list, size s at x, y: filled when connected, hollow
 * when connecting. The corners are cut, which looks round at this size.
 */
static void draw_dot(Tdl::Pen *pen, Tdl::coord_t x, Tdl::coord_t y, Tdl::coord_t s, bool filled)
{
	if (filled) {
		pen->fill_rect(x + 1, y, s - 2, s);
		pen->fill_rect(x, y + 1, s, s - 2);
		return;
	}
	pen->fill_rect(x + 1, y, s - 2, 1);
	pen->fill_rect(x + 1, y + s - 1, s - 2, 1);
	pen->fill_rect(x, y + 1, 1, s - 2);
	pen->fill_rect(x + s - 1, y + 1, 1, s - 2);
}

static const Bt::Device *known_find(const Bt::Address *addr)
{
	const Bt::Device *dev;

	for (unsigned int i = 0; (dev = Bt::known_info(i)); i++)
		if (dev->addr.type == addr->type &&
		    !memcmp(dev->addr.bytes, addr->bytes, sizeof(addr->bytes)))
			return dev;
	return nullptr;
}

/* Forget a device, after asking. The known devices don't change while
 * it is shown: forgetting is done from here.
 */
class ForgetPage : public Tdl::ListPage
{
public:
	ForgetPage(const Bt::Device *dev)
		: ListPage(s_title_font, s_item_font), m_dev(dev) { }

protected:
	const char *title() { return "Forget"; }
	const char *subtitle()
	{
		snprintf(s_title, sizeof(s_title), "%s?", dev_name(m_dev));
		return s_title;
	}
	unsigned int item_count() { return 2; }
	const char *item(unsigned int i) { return i == 0 ? "No" : "Yes"; }
	void selected(unsigned int i)
	{
		/* The device page goes when the device is gone (BT_EV_KNOWN) */
		if (i == 1)
			Bt::forget(&m_dev->addr);
		pop();
	}

private:
	const Bt::Device *m_dev;
};

/* A remembered device: whether it is connected, and forgetting it. Kept
 * by address, as forgetting a device moves the others in the list.
 */
class DevicePage : public Tdl::ListPage
{
public:
	DevicePage(const Bt::Address *addr)
		: ListPage(s_title_font, s_item_font), m_addr(*addr) { }

protected:
	const char *title()
	{
		const Bt::Device *dev = known_find(&m_addr);

		return dev ? dev_name(dev) : "Forgotten";
	}
	const char *subtitle()
	{
		const Bt::Device *dev = known_find(&m_addr);

		if (!dev)
			return nullptr;
		if (dev->connected)
			return "Status: Connected";
		return dev->connecting ? "Status: Connecting..." : "Status: Disconnected";
	}

	/* Connect or Disconnect, Forget, Back */
	unsigned int item_count() { return 3; }
	const char *item(unsigned int i)
	{
		const Bt::Device *dev = known_find(&m_addr);

		switch (i) {
		case 0:
			return dev && (dev->connected || dev->connecting) ? "Disconnect" : "Connect";
		case 1:
			return "Forget";
		default:
			return "Back";
		}
	}
	void selected(unsigned int i)
	{
		const Bt::Device *dev = known_find(&m_addr);

		if (i == 0 && dev) {
			if (dev->connected || dev->connecting)
				Bt::disconnect(&m_addr);
			else
				Bt::connect(&m_addr);
		} else if (i == 1 && dev) {
			(new ForgetPage(dev))->push();
		} else {
			pop();
		}
	}

	bool event(const Tdl::event_t &ev)
	{
		switch (ev.type) {
		case BT_EV_KNOWN:
		case BT_EV_CONNECTION:
			/* Forgotten: nothing left to show */
			if (!known_find(&m_addr)) {
				pop();
				return true;
			}
			refresh();
			return true;
		}
		return ListPage::event(ev);
	}

private:
	Bt::Address	m_addr;
};

/* Pairing one device: what is happening, the passkey to type. The device
 * is a scan result, which stays where it is while the scan page is
 * under this one.
 */
class PairPage : public Tdl::Page
{
public:
	PairPage(const Bt::Device *dev) : m_dev(dev)
	{
		Bt::pair_start(&m_dev->addr);
	}

	~PairPage()
	{
		Bt::pair_stop();
	}

protected:
	void draw()
	{
		Tdl::Display *d = disp();
		Tdl::Texter t(d, s_title_font);
		Tdl::coord_t title_h = s_title_font->get_ascent() + s_title_font->get_descent();
		Tdl::coord_t line_h = s_item_font->get_ascent() + s_item_font->get_descent();
		Tdl::coord_t y = title_h + 2;

		d->clear();
		t.moveto(0, s_title_font->get_ascent());
		t.write("Pairing");
		t.line(0, title_h, d->get_width() - 1, title_h);

		t.set_font(s_item_font);
		line(&t, &y, line_h, dev_name(m_dev));
		switch (Bt::pair_state()) {
		case Bt::PAIR_IDLE:
			break;
		case Bt::PAIR_CONNECTING:
			line(&t, &y, line_h, "Connecting...");
			break;
		case Bt::PAIR_AUTHENTICATING:
			line(&t, &y, line_h, "Authenticating...");
			break;
		case Bt::PAIR_PASSKEY:
			line(&t, &y, line_h, "Type on the keyboard:");
			snprintf(s_title, sizeof(s_title), "%06lu",
				 (unsigned long)Bt::pair_passkey());
			t.set_font(s_title_font);
			line(&t, &y, title_h, s_title);
			t.set_font(s_item_font);
			line(&t, &y, line_h, "then Enter");
			break;
		case Bt::PAIR_DONE:
			line(&t, &y, line_h, "Paired and connected");
			break;
		case Bt::PAIR_FAILED:
			line(&t, &y, line_h, "Failed:");
			line(&t, &y, line_h, Bt::pair_error());
			break;
		case Bt::PAIR_CANCELLED:
			line(&t, &y, line_h, "Cancelled");
			break;
		}
	}

	/* The display stays on while the pairing is in progress */
	void tick()
	{
		if (in_progress())
			poke();
	}

	/* Over, it goes back on idle like the list pages */
	void blanked()
	{
		pop();
	}

	/* Back cancels; once it's over, OK goes back too */
	bool event(const Tdl::event_t &ev)
	{
		switch (ev.type) {
		case BT_EV_PAIR:
			refresh();
			return true;
		case UI_EV_PREV:
		case UI_EV_NEXT:
			poke();
			return true;
		case UI_EV_OK:
			if (poke())
				return true;
			if (!in_progress())
				pop();
			return true;
		case UI_EV_BACK:
			if (poke())
				return true;
			pop();
			return true;
		}
		return Page::event(ev);
	}

private:
	static bool in_progress()
	{
		Bt::PairState s = Bt::pair_state();

		return s == Bt::PAIR_CONNECTING || s == Bt::PAIR_AUTHENTICATING ||
		       s == Bt::PAIR_PASSKEY;
	}

	/* Write a line of h pixels at *y, and move *y down past it */
	static void line(Tdl::Texter *t, Tdl::coord_t *y, Tdl::coord_t h, const char *text)
	{
		t->moveto(0, *y + h - 1);
		t->write(text);
		*y += h;
	}

	const Bt::Device *m_dev;
};

/* Scanning for devices to pair, then pairing the one selected. The
 * scan stops when the page goes. While it scans, a spinner turns at the
 * right of the title.
 */
class ScanBTPage : public Tdl::ListPage
{
public:
	ScanBTPage() : ListPage(s_title_font, s_item_font), m_frame(0)
	{
		Bt::scan_start();
		m_next_frame = Tdl::TimeStamp::timeout_ms(SPINNER_MS);
	}

	~ScanBTPage()
	{
		Bt::scan_stop();
	}

protected:
	const char *title() { return "Pair with:"; }

	void draw()
	{
		ListPage::draw();
		if (!Bt::scanning())
			return;

		const Icon &icon = *icon_spinner[m_frame];
		Tdl::Display *d = disp();
		Tdl::Pen pen(d);
		Tdl::coord_t title_h = s_title_font->get_ascent() + s_title_font->get_descent();

		draw_icon(pen, d->get_width() - icon.width - 1, (title_h - icon.height) / 2, icon);
	}

	/* Back from pairing, which stopped the scan: scan afresh, as when
	 * the page opens, so that the devices just paired go and the others
	 * are found
	 */
	void uncovered()
	{
		Bt::scan_start();
		m_next_frame = Tdl::TimeStamp::timeout_ms(SPINNER_MS);
		set_selection(0);
	}

	void tick()
	{
		ListPage::tick();
		if (!Bt::scanning() || !m_next_frame.reached())
			return;
		m_frame = (m_frame + 1) % 4;
		m_next_frame = Tdl::TimeStamp::timeout_ms(SPINNER_MS);
		refresh();
	}

	/* The devices, then "Scan again" once the scan has stopped, then
	 * Back
	 */
	unsigned int item_count() { return Bt::found_count() + (Bt::scanning() ? 1 : 2); }
	const char *item(unsigned int i)
	{
		unsigned int n = Bt::found_count();

		if (i < n)
			return dev_name(Bt::found_info(i));
		if (i == n && !Bt::scanning())
			return "Scan again";
		return "Back";
	}
	void selected(unsigned int i)
	{
		unsigned int n = Bt::found_count();

		if (i < n) {
			(new PairPage(Bt::found_info(i)))->push();
		} else if (i == n && !Bt::scanning()) {
			Bt::scan_start();
			m_next_frame = Tdl::TimeStamp::timeout_ms(SPINNER_MS);
			set_selection(0);
		} else {
			pop();
		}
	}

	bool event(const Tdl::event_t &ev)
	{
		switch (ev.type) {
		case BT_EV_FOUND_NEW:
		case BT_EV_FOUND_UPDATE:
		case BT_EV_SCAN_DONE:
			refresh();
			return true;
		}
		return ListPage::event(ev);
	}

private:
	unsigned int	m_frame;
	Tdl::TimeStamp	m_next_frame;
};

/* Turning Bluetooth on or off, then, when on, "Pair new...", then the
 * remembered devices
 */
class BluetoothPage : public Tdl::ListPage
{
public:
	BluetoothPage() : ListPage(s_title_font, s_item_font) { }

protected:
	/* For every page of the module: those that draw their own read
	 * s_title_font and s_item_font
	 */
	void set_fonts(Tdl::Font *title_font, Tdl::Font *item_font)
	{
		ListPage::set_fonts(title_font, item_font);
		if (title_font)
			s_title_font = title_font;
		if (item_font)
			s_item_font = item_font;
	}

	const char *title() { return "Bluetooth"; }

	/* The first device's item: after "Pair new..." only when on */
	static unsigned int first_dev() { return Bt::enabled() ? 2 : 1; }

	unsigned int item_count() { return first_dev() + Bt::known_count() + 1; }
	const char *item(unsigned int i)
	{
		unsigned int d = first_dev();

		if (i == 0)
			return Bt::enabled() ? "Turn off" : "Turn on";
		if (i < d)
			return "Pair new...";
		if (i - d < Bt::known_count())
			return dev_name(Bt::known_info(i - d));
		return "Back";
	}
	void selected(unsigned int i)
	{
		unsigned int d = first_dev();

		if (i == 0) {
			Bt::set_enabled(!Bt::enabled());
			refresh();
		} else if (i < d) {
			(new ScanBTPage())->push();
		} else if (i - d < Bt::known_count()) {
			(new DevicePage(&Bt::known_info(i - d)->addr))->push();
		} else {
			pop();
		}
	}

	/* A column for the devices' dots: room for one on every row */
	Tdl::coord_t dot_size()
	{
		Tdl::coord_t s = item_font()->get_ascent() / 2;

		return s < 5 ? 5 : s;
	}
	Tdl::coord_t mark_width() { return dot_size() + DOT_GAP; }
	void draw_mark(Tdl::Pen *pen, unsigned int i, Tdl::coord_t x, Tdl::coord_t y,
		       Tdl::coord_t w, Tdl::coord_t h)
	{
		unsigned int d = first_dev();
		const Bt::Device *dev = i >= d ? Bt::known_info(i - d) : nullptr;
		Tdl::coord_t s = dot_size();

		if (dev && (dev->connected || dev->connecting))
			draw_dot(pen, x, y + (item_font()->get_ascent() - s) / 2, s,
				 dev->connected);
	}

	bool event(const Tdl::event_t &ev)
	{
		if (ev.type == BT_EV_KNOWN || ev.type == BT_EV_CONNECTION) {
			refresh();
			return true;
		}
		return ListPage::event(ev);
	}

private:
	static const Tdl::coord_t DOT_GAP = 3;
};

Tdl::Page *bt_page_new(Tdl::Font *title_font, Tdl::Font *item_font)
{
	s_title_font = title_font;
	s_item_font = item_font;
	return new BluetoothPage();
}
