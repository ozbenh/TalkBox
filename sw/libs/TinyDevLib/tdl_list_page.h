#ifndef _TDL_LIST_PAGE_H
#define _TDL_LIST_PAGE_H

#include "tdl_page.h"
#include "tdl_text.h"

namespace Tdl {

	/*
	 * A page with a title, maybe a subtitle, a rule under them, and a
	 * list of items to choose from. Each item has a pixel of margin above and
	 * left of its text; the selected item is shown inverted, margin
	 * included, down to the end of its line. The list
	 * scrolls to keep the selection in view, and a small triangle at
	 * the right of the first or last row shown tells there is more
	 * above or below. When the selected item's text is too wide for its
	 * row, the text scrolls left until its end shows, then starts over;
	 * another item selected starts from the left again.
	 *
	 * A subclass provides the title, the items and what selecting one
	 * does. The application tells all list pages which of its events
	 * move the selection, select, and go back (set_events()).
	 *
	 * A page that isn't selectable shows its items as plain lines, to
	 * read: it inverts none, and the previous and next events scroll the
	 * lines. The select event goes back there, as the back event does.
	 *
	 * When the display is blanked, a list page on top goes back (back()).
	 * Pages are told from the top down, so the list pages under it go
	 * back in turn, down to the first page that stays.
	 */
	class ListPage : public Page {
	public:
		/* The application's events for: previous item, next item,
		 * select the item, go back. 0 for one that isn't used.
		 */
		static void	set_events(uint32_t prev, uint32_t next,
					   uint32_t select, uint32_t back);

	protected:
		/* The title and the items each have their font. Pass false for
		 * selectable to show the items as lines to read.
		 */
		ListPage(Font *title_font, Font *item_font, bool selectable = true);

		/* The title: one line or more, separated by '\n'. nullptr or
		 * "" for no title (and no rule)
		 */
		virtual const char *	title() = 0;

		/* Lines under the title, in the item font, above the rule.
		 * nullptr or "" for none. Like title(), separated by '\n'.
		 */
		virtual const char *	subtitle() { return nullptr; }

		virtual unsigned int	item_count() = 0;

		/* Item i's text. It only needs to stay valid until the next
		 * call to item(), so it can be built in one buffer.
		 */
		virtual const char *	item(unsigned int i) = 0;

		/* Item i was selected. May pop the page: return at once
		 * after that. A page that isn't selectable never gets it.
		 */
		virtual void		selected(unsigned int i) { }

		/* The back event, or the display blanked. By default the page
		 * is popped: return at once after calling it.
		 */
		virtual void		back() { pop(); }

		inline unsigned int	selection() const { return m_sel; }
		void			set_selection(unsigned int i);

		/* A column kept left of every item's text, for a mark (none
		 * by default), and item i's mark, drawn in it: the column is
		 * at x, w wide, the text's line from y, h high. The pen is
		 * already in the colour that shows on the row (black on the
		 * selected row's inversion).
		 */
		virtual coord_t		mark_width() { return 0; }
		virtual void		draw_mark(Pen *pen, unsigned int i, coord_t x, coord_t y,
						  coord_t w, coord_t h) { }
		inline Font *		item_font() const { return m_item_font; }

		virtual void		draw();
		virtual bool		event(const event_t &ev);
		/* Scroll the selected item's text when it's too wide. A
		 * subclass that overrides tick() calls it too.
		 */
		virtual void		tick();
		/* Takes them for the title and the items. A subclass that
		 * overrides it calls it too.
		 */
		virtual void		set_fonts(Font *title_font, Font *item_font);
		virtual void		blanked() { if (!is_covered()) back(); }

	private:
		/* Pixels above and left of an item's text, inverted with it */
		static const coord_t ITEM_MARGIN = 1;

		/* Width of the triangles that show there is more above or
		 * below, odd; they are (ARROW_W + 1) / 2 high
		 */
		static const coord_t ARROW_W = 5;

		/* The selected item's text, when too wide, waits
		 * HSCROLL_PAUSE_MS at each end, and in between moves
		 * HSCROLL_STEP pixels left every HSCROLL_STEP_MS
		 */
		static const uint32_t HSCROLL_PAUSE_MS = 1000;
		static const uint32_t HSCROLL_STEP_MS = 80;
		static const coord_t HSCROLL_STEP = 2;

		void		draw_arrow(Pen *pen, coord_t row_y, coord_t row_h,
					   bool up, bool selected);

		static uint32_t	s_ev_prev, s_ev_next, s_ev_select, s_ev_back;

		Font *		m_title_font;
		Font *		m_item_font;
		bool		m_selectable;
		unsigned int	m_sel;	/* selected item */
		unsigned int	m_top;	/* first item shown */
		unsigned int	m_rows;	/* rows the last draw had room for */
		coord_t		m_hscroll;	/* how far the selected text is left */
		coord_t		m_hscroll_max;	/* how far it can go, 0 if it fits */
		TimeStamp	m_hscroll_next;	/* when it moves next */
		coord_t		m_sel_y;	/* the selected row's top, as drawn */
		coord_t		m_sel_h;	/* and its height */
	};

	/*
	 * A list of options to choose one from, the current one marked (a
	 * small square left of its text), the selection starting on it.
	 * Choosing one, or going back, closes the page (it pops and
	 * deletes itself), then sends the target an event of the
	 * application's: its data is the index of the option chosen, or
	 * CANCELLED (back, a last item for that if one is given, or the
	 * display blanked).
	 */
	class ListPageSelector : public ListPage {
	public:
		static constexpr uint32_t CANCELLED = 0xffffffffu;

		/* title: as title(). options: count strings, kept by the
		 * caller while the page is up. current: the one marked (none
		 * if count or more). back: the text of a last item that
		 * cancels, nullptr for none. target gets ev when it closes.
		 */
		ListPageSelector(Font *title_font, Font *item_font, const char *title,
				 const char *const *options, unsigned int count,
				 unsigned int current, const char *back,
				 EventReceiver *target, uint32_t ev);

	protected:
		virtual const char *	title()			{ return m_title; }
		virtual unsigned int	item_count();
		virtual const char *	item(unsigned int i);
		virtual void		selected(unsigned int i);
		virtual void		back()			{ close(CANCELLED); }
		virtual coord_t		mark_width();
		virtual void		draw_mark(Pen *pen, unsigned int i, coord_t x, coord_t y,
						  coord_t w, coord_t h);

	private:
		/* Space between the mark and the text */
		static const coord_t MARK_GAP = 2;

		coord_t		mark_size();
		void		close(uint32_t chosen);

		const char *		m_title;
		const char *const *	m_options;
		unsigned int		m_count;
		unsigned int		m_current;
		const char *		m_back;
		EventReceiver *		m_target;
		uint32_t		m_ev;
	};
};

#endif /* _TDL_LIST_PAGE_H */
