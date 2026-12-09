#ifndef _TDL_PAGE_H
#define _TDL_PAGE_H

#include <cstdint>

#include "tdl_common.h"
#include "tdl_display.h"
#include "tdl_event.h"
#include "tdl_poll.h"

namespace Tdl {

	class Page;
	class Font;

	/*
	 * A stack of pages, of which only the top one is shown.
	 *
	 * The stack is an event receiver: it gives events to the top page,
	 * and to its own "up" receiver (typically the application) when
	 * there is no page. A page passes what it doesn't handle to that
	 * same "up" receiver, never to the pages below it.
	 *
	 * The stack is also a poller: attached to the application's poll
	 * loop, it ticks the top page on every pass.
	 */
	class PageStack : public EventReceiver, public Poller {
		friend class Page;

	public:
		PageStack(Display *disp, uint32_t autoblank = 10,
			  EventReceiver *up = nullptr);
		~PageStack();

		static PageStack *Default() { return s_def_stack; }

		void set_default();

		/* Pass 0 for no autoblank */
		void set_autoblank(uint32_t seconds);

		/* With autodim on, the autoblank time dims the display instead
		 * of blanking it: it goes to the blanked contrast, keeps the
		 * top page shown and drawn, and the pages aren't told. The key
		 * that brings it back also acts on the page, as poke() returns
		 * false for it. Off by default.
		 */
		void set_autodim(bool on);

		/* The display's contrast (Display::set_contrast()) while
		 * shown, and while blanked; 255 and 0 by default. Applied at
		 * once, as the display is now.
		 */
		void set_contrast(uint8_t normal, uint8_t blanked);

		/* Give an event to the top page */
		virtual bool event(const event_t &ev);

		/* On every pass of the poll loop: ticks the top page, and
		 * blanks the display when the autoblank time has passed
		 */
		virtual void poll();

		/* Force blank: the display is cleared, refreshed, and set to
		 * the blanked contrast (0 turns the panel off)
		 */
		void blank();

		/* Force unblank: the top page is drawn, then the display set
		 * to the normal contrast. It also ends a dim.
		 */
		void unblank();

		/* New fonts for every page on the stack (Page::set_fonts()),
		 * then the top page drawn again. nullptr keeps a font. The
		 * fonts replaced can be freed once it returns, unless a page
		 * kept them on purpose.
		 */
		void set_pages_fonts(Font *title_font, Font *item_font);
		
	private:
		void push_page(Page *page);
		void pop_page(Page *page);

		inline void recalc_blank()
		{ m_blank_target = TimeStamp::timeout_ms(m_autoblank * 1000); }

		bool poke();

		static PageStack *s_def_stack;

		Display *m_disp;
		Page *m_first;
		TimeStamp m_blank_target;
		uint32_t m_autoblank;
		uint8_t m_contrast_normal;
		uint8_t m_contrast_blanked;
		bool m_blank;
		bool m_autodim;
		bool m_dimmed;
	};
	
	class Page : public EventReceiver {
		friend class PageStack;

	public:
		/* Virtual because pop() deletes the page through a Page pointer */
		virtual ~Page() {}

		/* Push page on top */
		void push(PageStack *stack = NULL);

		/* Pop the page, which must be on top. With destroy, the page
		 * is deleted: called from one of its own methods, return at
		 * once without touching it.
		 */
		void pop(bool destroy = true);

		/* Another page is on top of this one, or it isn't on a stack:
		 * it isn't shown, gets no events and no tick()
		 */
		bool is_covered() const;

	protected:
		Page() : m_next(nullptr), m_stack(nullptr) {}

		/* Subclass behaviours */
		virtual void draw() = 0;

		/* Another page was pushed on top of this one */
		virtual void covered() { }

		/* The page on top of this one was popped: it is on top again.
		 * By default it is drawn (refresh()).
		 */
		virtual void uncovered() { refresh(); }

		/* The display was blanked. Called on every page of the stack,
		 * from the top down, after the display is blanked. The page on
		 * top may pop itself, to go back on idle: return at once then,
		 * as it is deleted. The page under it is then on top when its
		 * own blanked() is called, and may do the same. A page that
		 * isn't on top can't pop itself. Does nothing by default.
		 */
		virtual void blanked() { }

		/* Called on every pass of the poll loop while the page is on
		 * top, whether anything happened or not
		 */
		virtual void tick() { }

		/* New fonts, for titles and for the rest (set_pages_fonts()),
		 * whether the page is on top or not; nullptr keeps that one.
		 * A page that keeps fonts takes them here, or does its own
		 * thing. Must not push or pop. Does nothing by default.
		 */
		virtual void set_fonts(Font *title_font, Font *item_font) { }

		/* Events, while the page is on top. By default any event
		 * unblanks the display (poke) and is passed up. Events are
		 * the application's to define; poking is separate so that a
		 * page can act on an event without unblanking.
		 */
		virtual bool event(const event_t &ev);

		/* Helpers */

		/* Restart the autoblank time, and unblank the display if it
		 * was blanked or dimmed. Return true if it was blanked: a page
		 * then usually ignores the event that woke it, so that the
		 * display comes back as it was. A dimmed page stayed in view,
		 * so the event acts on it as usual.
		 */
		bool poke(void) { return m_stack->poke(); }

		/* Draw, if the page isn't covered and the display isn't
		 * blanked. With r, draw the whole page, but send only the
		 * part in r to the display (Display::refresh()). Pass r only
		 * when nothing outside it changed since the last refresh.
		 */
		void refresh(const Rect *r = nullptr);
		inline Display *disp() { return m_stack->m_disp; }

	private:
		inline void do_draw(const Rect *r = nullptr) { draw(); disp()->refresh(r); }
		Page *m_next;
		PageStack *m_stack;
	};
};

#endif /* _TDL_PAGE_H */
