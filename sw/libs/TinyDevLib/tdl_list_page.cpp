#include <cstring>

#include "tdl_list_page.h"

using namespace Tdl;

uint32_t Tdl::ListPage::s_ev_prev;
uint32_t Tdl::ListPage::s_ev_next;
uint32_t Tdl::ListPage::s_ev_select;
uint32_t Tdl::ListPage::s_ev_back;

void Tdl::ListPage::set_events(uint32_t prev, uint32_t next,
			       uint32_t select, uint32_t back)
{
	s_ev_prev = prev;
	s_ev_next = next;
	s_ev_select = select;
	s_ev_back = back;
}

Tdl::ListPage::ListPage(Font *title_font, Font *item_font, bool selectable)
	: m_title_font(title_font), m_item_font(item_font), m_selectable(selectable), m_sel(0),
	  m_top(0), m_rows(0), m_hscroll(0), m_hscroll_max(0),
	  m_hscroll_next(TimeStamp::timeout_ms(HSCROLL_PAUSE_MS)), m_sel_y(0), m_sel_h(0)
{
}

void Tdl::ListPage::set_fonts(Font *title_font, Font *item_font)
{
	if (title_font)
		m_title_font = title_font;
	if (item_font)
		m_item_font = item_font;
}

/* The new selection's text starts from the left */
void Tdl::ListPage::set_selection(unsigned int i)
{
	m_sel = i;
	m_hscroll = 0;
	m_hscroll_next = TimeStamp::timeout_ms(HSCROLL_PAUSE_MS);
	refresh();
}

/* Write text line by line in font, from y down. Returns the y under it */
static coord_t write_lines(Texter *t, Font *font, const char *text, coord_t y)
{
	coord_t line_h = font->get_ascent() + font->get_descent();

	t->set_font(font);
	while (*text) {
		const char *end = strchr(text, '\n');
		size_t len = end ? end - text : strlen(text);
		char line[64];

		if (len >= sizeof(line))
			len = sizeof(line) - 1;
		memcpy(line, text, len);
		line[len] = 0;
		t->moveto(0, y + font->get_ascent());
		t->write(line);
		y += line_h;
		text = end ? end + 1 : text + strlen(text);
	}
	return y;
}

void Tdl::ListPage::draw()
{
	Display *d = disp();
	Texter t(d, m_title_font);
	coord_t width = d->get_width();
	coord_t y = 0;
	const char *ttl = title();
	const char *sub = subtitle();

	d->clear();

	/* The title and the subtitle, line by line, and a rule under them */
	if (ttl && *ttl)
		y = write_lines(&t, m_title_font, ttl, y);
	if (sub && *sub)
		y = write_lines(&t, m_item_font, sub, y);
	if (y) {
		t.line(0, y, width - 1, y);
		y += 2;
	}

	/* The items, each in a row: a pixel of margin above and left of
	 * its text, then its line (the font's line spacing, which leaves
	 * room under the text); the selected row's inversion covers just
	 * that, so the rows are a line plus a margin apart and the
	 * inversions of neighbouring rows would tile. Keep the selection in
	 * view. Without a selection, keep the rows filled down to the last
	 * item.
	 */
	t.set_font(m_item_font);
	coord_t line_h = m_item_font->get_ascent() + m_item_font->get_descent();
	coord_t row_h = line_h + ITEM_MARGIN;
	coord_t room = d->get_height() - y - row_h;
	coord_t mark_w = mark_width();
	unsigned int n = item_count();
	unsigned int rows = line_h > 0 && room >= 0 ? room / row_h + 1 : 0;

	m_rows = rows;
	m_hscroll_max = 0;
	if (!n || !rows)
		return;
	if (!m_selectable) {
		if (m_top + rows > n)
			m_top = n > rows ? n - rows : 0;
	} else {
		if (m_sel >= n)
			m_sel = n - 1;
		if (m_sel < m_top)
			m_top = m_sel;
		if (m_sel >= m_top + rows)
			m_top = m_sel - rows + 1;
	}

	/* The selected text scrolls left within the row, between the mark
	 * column and a margin at the right. Scrolled, it runs under the mark
	 * column, so fill the row's start again over it, and draw the mark
	 * after the text.
	 */
	coord_t text_x = ITEM_MARGIN + mark_w;
	coord_t text_room = width - text_x - ITEM_MARGIN;

	for (unsigned int i = m_top; i < n && i < m_top + rows; i++) {
		coord_t row_y = y + (i - m_top) * row_h;
		bool sel = m_selectable && i == m_sel;
		const char *text = item(i);
		coord_t shift = 0;

		if (sel) {
			coord_t text_w = text ? m_item_font->get_text_width(text) : 0;

			m_hscroll_max = text_w > text_room ? text_w - text_room : 0;
			if (m_hscroll > m_hscroll_max)
				m_hscroll = m_hscroll_max;
			shift = m_hscroll;
			m_sel_y = row_y;
			m_sel_h = row_h;
			t.fill_rect(0, row_y, width, row_h);
		}
		t.set_invert(sel);
		t.moveto(text_x - shift, row_y + ITEM_MARGIN + m_item_font->get_ascent());
		if (text)
			t.write(text);
		t.set_invert(false);
		if (shift)
			t.fill_rect(0, row_y, text_x, row_h);
		if (mark_w) {
			t.set_colour(sel ? 0 : 0xffffff);
			draw_mark(&t, i, ITEM_MARGIN, row_y + ITEM_MARGIN, mark_w, line_h);
			t.set_colour(0xffffff);
		}
	}

	/* More above or below: a triangle pointing that way at the right
	 * of the first or the last row shown
	 */
	if (m_top > 0)
		draw_arrow(&t, y, row_h, true, m_selectable && m_sel == m_top);
	if (m_top + rows < n)
		draw_arrow(&t, y + (rows - 1) * row_h, row_h, false,
			   m_selectable && m_sel == m_top + rows - 1);
}

void Tdl::ListPage::draw_arrow(Pen *pen, coord_t row_y, coord_t row_h, bool up,
			       bool selected)
{
	coord_t h = (ARROW_W + 1) / 2;
	coord_t cx = disp()->get_width() - ITEM_MARGIN - 1 - ARROW_W / 2;
	coord_t top = row_y + (row_h - h) / 2;

	/* Black on the selected row's inversion */
	pen->set_colour(selected ? 0 : 0xffffff);
	for (coord_t k = 0; k < h; k++) {
		coord_t ly = up ? top + k : top + h - 1 - k;

		pen->line(cx - k, ly, cx + k, ly);
	}
	pen->set_colour(0xffffff);
}

/* Move the selected item's text on when its time comes: from the left,
 * step by step to its end, then back to the left. Only the selected row
 * changes, so send only that row to the display.
 */
void Tdl::ListPage::tick()
{
	if (!m_selectable || !m_hscroll_max || !m_hscroll_next.reached())
		return;
	if (m_hscroll >= m_hscroll_max) {
		m_hscroll = 0;
	} else {
		m_hscroll += HSCROLL_STEP;
		if (m_hscroll > m_hscroll_max)
			m_hscroll = m_hscroll_max;
	}
	m_hscroll_next = TimeStamp::timeout_ms(m_hscroll == 0 || m_hscroll == m_hscroll_max
					       ? HSCROLL_PAUSE_MS : HSCROLL_STEP_MS);

	Rect row(0, m_sel_y, disp()->get_width(), m_sel_h);

	refresh(&row);
}

/* The key that wakes a blanked display does nothing else */
bool Tdl::ListPage::event(const event_t &ev)
{
	unsigned int n = item_count();

	if (!ev.type)
		return Page::event(ev);
	if (ev.type == s_ev_prev) {
		if (poke())
			return true;
		if (!m_selectable) {
			/* Scroll the lines down by one */
			if (m_top > 0) {
				m_top--;
				refresh();
			}
		} else if (m_sel > 0) {
			set_selection(m_sel - 1);
		}
		return true;
	}
	if (ev.type == s_ev_next) {
		if (poke())
			return true;
		if (!m_selectable) {
			/* Scroll the lines up by one, while some are still below */
			if (m_top + m_rows < n) {
				m_top++;
				refresh();
			}
		} else if (m_sel + 1 < n) {
			set_selection(m_sel + 1);
		}
		return true;
	}
	if (ev.type == s_ev_select) {
		if (poke())
			return true;
		/* Last: it may pop and delete this page */
		if (!m_selectable)
			back();
		else if (m_sel < n)
			selected(m_sel);
		return true;
	}
	if (ev.type == s_ev_back) {
		if (poke())
			return true;
		/* Last, as above */
		back();
		return true;
	}
	return Page::event(ev);
}

Tdl::ListPageSelector::ListPageSelector(Font *title_font, Font *item_font, const char *title,
					 const char *const *options, unsigned int count,
					 unsigned int current, const char *back,
					 EventReceiver *target, uint32_t ev)
	: ListPage(title_font, item_font), m_title(title), m_options(options),
	  m_count(count), m_current(current), m_back(back), m_target(target), m_ev(ev)
{
	if (current < count)
		set_selection(current);
}

unsigned int Tdl::ListPageSelector::item_count()
{
	return m_count + (m_back ? 1 : 0);
}

const char *Tdl::ListPageSelector::item(unsigned int i)
{
	return i < m_count ? m_options[i] : m_back;
}

void Tdl::ListPageSelector::selected(unsigned int i)
{
	close(i < m_count ? i : CANCELLED);
}

/* Half the font's ascent, 2 at least */
Tdl::coord_t Tdl::ListPageSelector::mark_size()
{
	coord_t s = item_font()->get_ascent() / 2;

	return s < 2 ? 2 : s;
}

Tdl::coord_t Tdl::ListPageSelector::mark_width()
{
	return mark_size() + MARK_GAP;
}

/* The current option's mark: a square, centred on the capitals' height */
void Tdl::ListPageSelector::draw_mark(Pen *pen, unsigned int i, coord_t x, coord_t y,
				      coord_t w, coord_t h)
{
	coord_t s = mark_size();

	if (i != m_current)
		return;
	pen->fill_rect(x, y + (item_font()->get_ascent() - s) / 2, s, s);
}

/* Pops (and deletes) the page first: the target may push another */
void Tdl::ListPageSelector::close(uint32_t chosen)
{
	EventReceiver *target = m_target;
	uint32_t ev = m_ev;

	pop();
	if (target)
		target->event(event_t { ev, chosen });
}
