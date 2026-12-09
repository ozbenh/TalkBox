#include <cstring>

#include "tdl_edit_page.h"

using namespace Tdl;

/* The wheel's characters, after its delete and confirm entries */
static const char WHEEL_CHARS[] =
	"abcdefghijklmnopqrstuvwxyz"
	"ABCDEFGHIJKLMNOPQRSTUVWXYZ"
	"0123456789"
	" !\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";

/* The reminder under the box, if it fits */
static const char HELP_1[] = "Short press to edit";
static const char HELP_2[] = "Long for Ok/Cancel";

uint32_t Tdl::EditPage::s_ev_prev;
uint32_t Tdl::EditPage::s_ev_next;
uint32_t Tdl::EditPage::s_ev_prev_up;
uint32_t Tdl::EditPage::s_ev_next_up;
uint32_t Tdl::EditPage::s_ev_ok;
uint32_t Tdl::EditPage::s_ev_ok_long;
uint32_t Tdl::EditPage::s_ev_back;
uint32_t Tdl::EditPage::s_ev_back_long;

void Tdl::EditPage::set_events(uint32_t prev, uint32_t next,
			       uint32_t prev_up, uint32_t next_up,
			       uint32_t ok, uint32_t ok_long,
			       uint32_t back, uint32_t back_long)
{
	s_ev_prev = prev;
	s_ev_next = next;
	s_ev_prev_up = prev_up;
	s_ev_next_up = next_up;
	s_ev_ok = ok;
	s_ev_ok_long = ok_long;
	s_ev_back = back;
	s_ev_back_long = back_long;
}

Tdl::EditPage::EditPage(Font *title_font, Font *item_font, const char *title,
			const char *label, char *text, unsigned int max_len,
			EventReceiver *target, uint32_t ev)
	: m_title_font(title_font), m_item_font(item_font), m_title(title), m_label(label),
	  m_dest(text), m_max_len(max_len), m_target(target), m_ev(ev),
	  m_wheel_shown(false), m_wheel_hiding(false), m_wheel_pix(nullptr)
{
#if TDL_EDIT_PAGE_SMOOTH
	m_scroll = 0;
	m_held = 0;
#endif
	/* Start on 'A' */
	m_entry = 2 + (strchr(WHEEL_CHARS, 'A') - WHEEL_CHARS);
	m_text = new char[max_len + 1];
	m_len = strnlen(text, max_len);
	memcpy(m_text, text, m_len);
	m_text[m_len] = 0;
	show_cursor();
}

Tdl::EditPage::~EditPage()
{
	delete[] m_text;
	delete m_wheel_pix;
}

void Tdl::EditPage::set_fonts(Font *title_font, Font *item_font)
{
	if (title_font)
		m_title_font = title_font;
	if (item_font)
		m_item_font = item_font;
}

unsigned int Tdl::EditPage::entry_count()
{
	return 2 + sizeof(WHEEL_CHARS) - 1;
}

/* Return the width of a character in font, 0 if the font doesn't have it */
static coord_t char_width(Font *font, char c)
{
	const Glyph *g = font->get_glyph((unsigned char)c);

	return g ? g->get_metrics().advance : 0;
}

/* Give the delete and confirm entries a square as high as the font's ascent */
coord_t Tdl::EditPage::entry_width(unsigned int i)
{
	if (i == ENTRY_DELETE || i == ENTRY_CONFIRM)
		return m_item_font->get_ascent() + 1;
	return char_width(m_item_font, WHEEL_CHARS[i - 2]);
}

/* Draw entry i with its baseline at y, white on black or inverted */
void Tdl::EditPage::draw_entry(Texter *t, unsigned int i, coord_t x, coord_t baseline,
			       bool inverted)
{
	coord_t asc = m_item_font->get_ascent();

	if (i != ENTRY_DELETE && i != ENTRY_CONFIRM) {
		char s[2] = { WHEEL_CHARS[i - 2], 0 };

		t->set_invert(inverted);
		t->moveto(x, baseline);
		t->write(s);
		t->set_invert(false);
		return;
	}

	/* Inverted, fill the cell as Texter does for a character, and draw
	 * the symbol in black on it
	 */
	if (inverted) {
		t->fill_rect(x, baseline - asc, entry_width(i),
			     asc + m_item_font->get_descent());
		t->set_colour(0);
	}

	/* The symbol sits where the capitals do, in the rows above the
	 * baseline, one column in from the left
	 */
	coord_t size = asc - 1;
	coord_t top = baseline - asc + 1;
	coord_t left = x + 1;

	if (i == ENTRY_DELETE) {
		/* A triangle pointing left, an odd number of rows high */
		coord_t h = size & 1 ? size : size - 1;
		coord_t half = h / 2;
		coord_t cy = top + (asc - h) / 2 + half;

		for (coord_t k = 0; k <= half; k++)
			t->line(left + k, cy - k, left + k, cy + k);
	} else {
		/* A check mark: a short stroke down, then a long one up */
		coord_t mid_x = left + size / 3;
		coord_t bottom = top + size - 1;

		t->line(left, top + size / 2, mid_x, bottom);
		t->line(mid_x, bottom, left + size - 1, top + 1);
	}
	t->set_colour(0xffffff);
}

/* Return the widest entry's width: the wheel keeps it while it turns */
coord_t Tdl::EditPage::wheel_width()
{
	coord_t w = 0;

	for (unsigned int i = 0; i < entry_count(); i++) {
		coord_t ew = entry_width(i);

		if (ew > w)
			w = ew;
	}
	return w;
}

/* Pop the wheel up over the page, in a box. The entry under the cursor rests
 * in an inverted band in the middle, at the cursor (x, baseline), with
 * WHEEL_SIDE entries above and below it. Draw the entries in the wheel's
 * pixmap first, which cuts off the ones that scroll past its edges, then
 * copy the pixmap into the box. Keep the box on the display.
 */
void Tdl::EditPage::draw_wheel(Texter *t, coord_t x, coord_t baseline)
{
	Display *d = disp();
	int n = entry_count();
	coord_t asc = m_item_font->get_ascent();
	coord_t line_h = asc + m_item_font->get_descent();
	coord_t col_w = wheel_width();
	coord_t pix_w = col_w + 2 * BOX_PAD;
	coord_t pix_h = (2 * WHEEL_SIDE + 1) * line_h + 2 * BOX_PAD;
	coord_t box_w = pix_w + 2, box_h = pix_h + 2;
	coord_t box_x = x - 1 - BOX_PAD;
	coord_t box_y = baseline - asc - WHEEL_SIDE * line_h - BOX_PAD - 1;

	if (box_x + box_w > d->get_width())
		box_x = d->get_width() - box_w;
	if (box_x < 0)
		box_x = 0;
	if (box_y + box_h > d->get_height())
		box_y = d->get_height() - box_h;
	if (box_y < 0)
		box_y = 0;

	/* A new font may need a pixmap of another size */
	if (m_wheel_pix && (m_wheel_pix->get_width() != pix_w ||
			    m_wheel_pix->get_height() != pix_h)) {
		delete m_wheel_pix;
		m_wheel_pix = nullptr;
	}
	if (!m_wheel_pix)
		m_wheel_pix = Pixmap::alloc(pix_w, pix_h, fmt_mono);

	Texter pt(m_wheel_pix, m_item_font);
	coord_t scroll = 0;

#if TDL_EDIT_PAGE_SMOOTH
	scroll = m_scroll;
#endif
	/* While the wheel scrolls, one more entry shows on each side */
	int side = WHEEL_SIDE + (scroll ? 1 : 0);

	m_wheel_pix->clear();
	for (int k = -side; k <= side; k++) {
		unsigned int e = ((int)m_entry + n + k) % n;

		draw_entry(&pt, e, BOX_PAD + (col_w - entry_width(e)) / 2,
			   BOX_PAD + asc + (WHEEL_SIDE + k) * line_h + scroll, false);
	}

	/* Invert the band in the middle */
	coord_t band_y = BOX_PAD + WHEEL_SIDE * line_h;

	for (coord_t py = band_y; py < band_y + line_h; py++)
		for (coord_t px = 0; px < pix_w; px++)
			m_wheel_pix->set_pixel(px, py, !m_wheel_pix->get_pixel(px, py));

	d->draw_image(m_wheel_pix, box_x + 1, box_y + 1);
	t->rect(box_x, box_y, box_w, box_h);
}

void Tdl::EditPage::draw()
{
	Display *d = disp();
	Texter t(d, m_title_font);
	coord_t w = d->get_width(), h = d->get_height();
	coord_t asc = m_item_font->get_ascent();
	coord_t line_h = asc + m_item_font->get_descent();
	coord_t y;

	d->clear();

	/* The title, and a rule under it, as on a list page */
	t.moveto(0, m_title_font->get_ascent());
	t.write(m_title);
	y = m_title_font->get_ascent() + m_title_font->get_descent();
	t.line(0, y, w - 1, y);
	y += 2;

	/* The label */
	t.set_font(m_item_font);
	t.moveto(0, y + asc);
	t.write(m_label);
	y += line_h;

	/* The box, with the text and the cursor in it. When they don't fit,
	 * leave out characters at the start of the text until they do.
	 */
	coord_t box_h = line_h + 2 * BOX_PAD + 2;
	coord_t inner_w = w - 2 * BOX_PAD - 2;
	coord_t baseline = y + 1 + BOX_PAD + asc;
	coord_t cursor_w = entry_width(m_entry);
	coord_t text_w = 0;
	unsigned int start = 0;

	for (unsigned int i = 0; i < m_len; i++)
		text_w += char_width(m_item_font, m_text[i]);
	while (start < m_len && text_w + cursor_w > inner_w)
		text_w -= char_width(m_item_font, m_text[start++]);

	t.rect(0, y, w, box_h);
	t.moveto(1 + BOX_PAD, baseline);
	t.write(m_text + start);

	coord_t cursor_x = 1 + BOX_PAD + text_w;

	draw_entry(&t, m_entry, cursor_x, baseline, m_cursor_on);
	y += box_h;

	/* The reminder, both lines or none */
	if (y + 1 + 2 * line_h <= h) {
		t.moveto(0, y + 1 + asc);
		t.write(HELP_1);
		t.moveto(0, y + 1 + line_h + asc);
		t.write(HELP_2);
	}

	if (m_wheel_shown)
		draw_wheel(&t, cursor_x, baseline);
}

/* Hide the wheel when its time comes, scroll it, and blink the cursor */
void Tdl::EditPage::tick()
{
	bool changed = false;

	if (m_wheel_hiding && m_wheel_hide.reached()) {
		hide_wheel();
		changed = true;
	}

#if TDL_EDIT_PAGE_SMOOTH
	/* Once per frame at most, move the entries by as much as the time since
	 * they last moved asks for. Past TDL_EDIT_PAGE_HOLD_MS, a held arrow
	 * scrolls the wheel at a speed in pixels per frame that grows with
	 * time. Otherwise the entries move back towards their place.
	 */
	TimeStamp now = TimeStamp::now();
	int64_t ms = m_scroll_at.diff_ms(now);
	int64_t held_ms = m_held ? m_held_since.diff_ms(now) : 0;

	if ((m_held || m_scroll) && ms >= SCROLL_FRAME_MS) {
		coord_t line_h = m_item_font->get_ascent() + m_item_font->get_descent();

		if (held_ms >= TDL_EDIT_PAGE_HOLD_MS) {
			int64_t scroll_ms = held_ms - TDL_EDIT_PAGE_HOLD_MS;
			coord_t speed = 1;

			if (scroll_ms >= TDL_EDIT_PAGE_ACCEL_FIRST_MS)
				speed = 2 + (scroll_ms - TDL_EDIT_PAGE_ACCEL_FIRST_MS) /
					TDL_EDIT_PAGE_ACCEL_MS;

			if (speed > line_h)
				speed = line_h;
			scroll_by(m_held > 0, speed * ms / SCROLL_FRAME_MS);
			changed = true;
		} else if (m_scroll) {
			coord_t step = ms * line_h / SCROLL_ENTRY_MS;

			if (step < 1)
				step = 1;
			if (m_scroll > 0)
				m_scroll = m_scroll > step ? m_scroll - step : 0;
			else
				m_scroll = -m_scroll > step ? m_scroll + step : 0;
			changed = true;
		}
		m_scroll_at = now;
	}
#endif
	if (m_blink.reached()) {
		m_cursor_on = !m_cursor_on;
		m_blink = TimeStamp::timeout_ms(BLINK_MS);
		changed = true;
	}
	if (changed)
		refresh();
}

/* Turn the cursor on, for a full period, so that a change shows at once */
void Tdl::EditPage::show_cursor()
{
	m_cursor_on = true;
	m_blink = TimeStamp::timeout_ms(BLINK_MS);
}

/* Turn the wheel by one entry, and show it */
void Tdl::EditPage::turn(bool next)
{
	unsigned int n = entry_count();

	m_entry = next ? (m_entry + 1) % n : (m_entry + n - 1) % n;
	m_wheel_shown = true;
	m_wheel_hiding = false;
#if TDL_EDIT_PAGE_SMOOTH
	/* Draw the entries where they were, one entry away, then let tick()
	 * scroll them to their place. When the wheel turns faster than it
	 * scrolls, let them jump to stay one entry away at most.
	 */
	coord_t line_h = m_item_font->get_ascent() + m_item_font->get_descent();

	if (!m_scroll)
		m_scroll_at = TimeStamp::now();
	m_scroll += next ? line_h : -line_h;
	if (m_scroll > line_h)
		m_scroll = line_h;
	if (m_scroll < -line_h)
		m_scroll = -line_h;
#endif
}

#if TDL_EDIT_PAGE_SMOOTH
/* Scroll the entries by px towards the next ones (up) or the previous ones
 * (down). The entry closest to the band is the one under the cursor.
 */
void Tdl::EditPage::scroll_by(bool next, coord_t px)
{
	unsigned int n = entry_count();
	coord_t line_h = m_item_font->get_ascent() + m_item_font->get_descent();

	if (next) {
		m_scroll -= px;
		while (m_scroll < -line_h / 2) {
			m_entry = (m_entry + 1) % n;
			m_scroll += line_h;
		}
	} else {
		m_scroll += px;
		while (m_scroll > line_h / 2) {
			m_entry = (m_entry + n - 1) % n;
			m_scroll -= line_h;
		}
	}
}
#endif

void Tdl::EditPage::hide_wheel()
{
	m_wheel_shown = false;
	m_wheel_hiding = false;
#if TDL_EDIT_PAGE_SMOOTH
	m_scroll = 0;
#endif
}

/* Add the character under the cursor, if it is one and there is room */
void Tdl::EditPage::add_char()
{
	if (m_entry == ENTRY_DELETE || m_entry == ENTRY_CONFIRM || m_len >= m_max_len)
		return;
	m_text[m_len++] = WHEEL_CHARS[m_entry - 2];
	m_text[m_len] = 0;
}

void Tdl::EditPage::delete_char()
{
	if (m_len)
		m_text[--m_len] = 0;
}

/* The button that wakes the display does nothing else */
bool Tdl::EditPage::event(const event_t &ev)
{
	uint32_t type = ev.type;

	if (!type)
		return Page::event(ev);

	/* A release only starts the wheel's time to go away, and doesn't
	 * wake the display
	 */
	if (type == s_ev_prev_up || type == s_ev_next_up) {
#if TDL_EDIT_PAGE_SMOOTH
		m_held = 0;
#endif
		if (m_wheel_shown) {
			m_wheel_hiding = true;
			m_wheel_hide = TimeStamp::timeout_ms(TDL_EDIT_PAGE_WHEEL_HIDE_MS);
		}
		return true;
	}

	if (type != s_ev_prev && type != s_ev_next && type != s_ev_ok &&
	    type != s_ev_ok_long && type != s_ev_back && type != s_ev_back_long)
		return Page::event(ev);
	if (poke())
		return true;

	/* Closing pops and deletes the page: return at once after it */
	if (type == s_ev_prev || type == s_ev_next) {
		int dir = type == s_ev_next ? 1 : -1;

#if TDL_EDIT_PAGE_SMOOTH
		/* The button's repeats: tick() scrolls the wheel while it's held */
		if (m_held == dir)
			return true;
		m_held = dir;
		m_held_since = TimeStamp::now();
#endif
		turn(dir > 0);
	} else if (type == s_ev_ok) {
		if (m_entry == ENTRY_CONFIRM) {
			close(CONFIRMED);
			return true;
		}
		if (m_entry == ENTRY_DELETE)
			delete_char();
		else
			add_char();
	} else if (type == s_ev_ok_long) {
		close(CONFIRMED);
		return true;
	} else if (type == s_ev_back) {
		delete_char();
	} else {
		close(CANCELLED);
		return true;
	}
	show_cursor();
	refresh();
	return true;
}

/* Pop (and delete) the page first: the target may push another */
void Tdl::EditPage::close(uint32_t result)
{
	EventReceiver *target = m_target;
	uint32_t ev = m_ev;

	if (result == CONFIRMED)
		memcpy(m_dest, m_text, m_len + 1);
	pop();
	if (target)
		target->event(event_t { ev, result });
}
