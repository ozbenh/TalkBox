#ifndef _TDL_EDIT_PAGE_H
#define _TDL_EDIT_PAGE_H

#include "tdl_page.h"
#include "tdl_text.h"

/* Set to 0 to turn the wheel in one step instead of scrolling it smoothly */
#ifndef TDL_EDIT_PAGE_SMOOTH
#define TDL_EDIT_PAGE_SMOOTH	1
#endif

/* With TDL_EDIT_PAGE_SMOOTH, how long an arrow must be held before the wheel
 * scrolls on its own, when it first scrolls one pixel per frame faster after
 * that, and how often it does again, in ms
 */
#ifndef TDL_EDIT_PAGE_HOLD_MS
#define TDL_EDIT_PAGE_HOLD_MS		400
#endif
#ifndef TDL_EDIT_PAGE_ACCEL_FIRST_MS
#define TDL_EDIT_PAGE_ACCEL_FIRST_MS	200
#endif
#ifndef TDL_EDIT_PAGE_ACCEL_MS
#define TDL_EDIT_PAGE_ACCEL_MS		1000
#endif

/* How long the wheel stays up after the user releases the arrow, in ms */
#ifndef TDL_EDIT_PAGE_WHEEL_HIDE_MS
#define TDL_EDIT_PAGE_WHEEL_HIDE_MS	500
#endif

namespace Tdl {

	/*
	 * A page to type a line of text with four buttons. It shows a title, a
	 * rule, a label, and the text in a box, with a blinking cursor after it.
	 * Under the cursor sits an entry of a wheel, which the previous and next
	 * events turn. The wheel holds a delete entry (a triangle pointing left),
	 * a confirm entry (a check mark), and the printable characters, and
	 * starts on 'A'. While the user holds an arrow, the wheel pops up over
	 * the page and shows five entries, the cursor's inverted in the middle
	 * and two on each side, above and below it. With TDL_EDIT_PAGE_SMOOTH,
	 * the entries scroll smoothly through the middle as the wheel turns, and
	 * holding an arrow scrolls the wheel on its own after
	 * TDL_EDIT_PAGE_HOLD_MS: one pixel per frame first, one more after
	 * TDL_EDIT_PAGE_ACCEL_FIRST_MS, then one more every
	 * TDL_EDIT_PAGE_ACCEL_MS, up to an entry per frame. The page then
	 * ignores the button's own repeats, and needs its release events.
	 * Without TDL_EDIT_PAGE_SMOOTH, the repeats turn the wheel.
	 * The wheel goes away TDL_EDIT_PAGE_WHEEL_HIDE_MS after the user releases
	 * the arrow, unless an arrow comes again before.
	 *
	 * A short OK adds the character under the cursor to the text, deletes the
	 * last character on the delete entry, and confirms on the confirm entry.
	 * A long OK confirms the text as it is: the character under the cursor
	 * counts only once a short OK adds it. A short Back deletes the last
	 * character and a long Back cancels. When there is room, two lines under
	 * the box remind the user of this.
	 *
	 * Confirming copies the text to the caller's buffer. Confirming or
	 * cancelling closes the page (it pops and deletes itself), then sends
	 * the target an event of the application's, with CONFIRMED or CANCELLED
	 * as its data.
	 *
	 * The page stays up when the display blanks, so that a long text isn't
	 * lost.
	 */
	class EditPage : public Page {
	public:
		static constexpr uint32_t CONFIRMED = 0;
		static constexpr uint32_t CANCELLED = 0xffffffffu;

		/* Set the application's events for: the previous and next
		 * entries, their buttons' releases, OK, a long OK, Back and a
		 * long Back
		 */
		static void	set_events(uint32_t prev, uint32_t next,
					   uint32_t prev_up, uint32_t next_up,
					   uint32_t ok, uint32_t ok_long,
					   uint32_t back, uint32_t back_long);

		/* The caller keeps title and label while the page is up. text
		 * holds max_len characters and a 0, and the page starts with
		 * what it holds. The page sends ev to target when it closes.
		 */
		EditPage(Font *title_font, Font *item_font, const char *title,
			 const char *label, char *text, unsigned int max_len,
			 EventReceiver *target, uint32_t ev);
		~EditPage();

	protected:
		virtual void	draw();
		virtual void	tick();
		virtual bool	event(const event_t &ev);
		virtual void	set_fonts(Font *title_font, Font *item_font);

	private:
		/* The wheel's first two entries, before the characters */
		static const unsigned int ENTRY_DELETE = 0;
		static const unsigned int ENTRY_CONFIRM = 1;

		/* How long the cursor stays on, and off */
		static const uint32_t BLINK_MS = 500;

		/* Pixels between the box's outline and the text */
		static const coord_t BOX_PAD = 1;

		/* The wheel's entries on each side of the cursor's */
		static const int WHEEL_SIDE = 2;

#if TDL_EDIT_PAGE_SMOOTH
		/* How long the wheel takes to scroll back by one entry, and how
		 * often it moves at most (a frame)
		 */
		static const uint32_t SCROLL_ENTRY_MS = 60;
		static const uint32_t SCROLL_FRAME_MS = 15;
#endif

		static unsigned int	entry_count();
		coord_t		entry_width(unsigned int i);
		void		draw_entry(Texter *t, unsigned int i, coord_t x, coord_t baseline,
					   bool inverted);
		coord_t		wheel_width();
		void		draw_wheel(Texter *t, coord_t x, coord_t baseline);
		void		hide_wheel();
		void		turn(bool next);
#if TDL_EDIT_PAGE_SMOOTH
		void		scroll_by(bool next, coord_t px);
#endif
		void		add_char();
		void		delete_char();
		void		show_cursor();
		void		close(uint32_t result);

		static uint32_t	s_ev_prev, s_ev_next, s_ev_prev_up, s_ev_next_up;
		static uint32_t	s_ev_ok, s_ev_ok_long, s_ev_back, s_ev_back_long;

		Font *		m_title_font;
		Font *		m_item_font;
		const char *	m_title;
		const char *	m_label;
		char *		m_dest;		/* the caller's buffer */
		char *		m_text;		/* the text being edited */
		unsigned int	m_len;
		unsigned int	m_max_len;
		EventReceiver *	m_target;
		uint32_t	m_ev;
		unsigned int	m_entry;	/* the wheel's entry under the cursor */
		bool		m_wheel_shown;
		bool		m_wheel_hiding;	/* an arrow was released */
		TimeStamp	m_wheel_hide;	/* when the wheel goes away then */
		bool		m_cursor_on;
		TimeStamp	m_blink;	/* when the cursor turns on or off */
		Pixmap *	m_wheel_pix;	/* the wheel's inside, drawn first there */
#if TDL_EDIT_PAGE_SMOOTH
		coord_t		m_scroll;	/* the entries' offset from their place */
		TimeStamp	m_scroll_at;	/* when they last moved */
		int		m_held;		/* the arrow held: 1 next, -1 previous, 0 none */
		TimeStamp	m_held_since;
#endif
	};
};

#endif /* _TDL_EDIT_PAGE_H */
