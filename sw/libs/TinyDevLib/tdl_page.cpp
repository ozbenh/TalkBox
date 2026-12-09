#include <cstring>

#include "tdl_page.h"

using namespace Tdl;

Tdl::PageStack *Tdl::PageStack::s_def_stack = nullptr;

void Tdl::Page::push(PageStack *stack)
{
	m_stack = stack ? stack : PageStack::Default();
	TDL_ASSERT(m_stack);
	set_up(m_stack->up());
	m_stack->push_page(this);
}

void Tdl::Page::pop(bool destroy)
{
	m_stack->pop_page(this);
	if (destroy)
		delete this;
}

bool Tdl::Page::event(const event_t &ev)
{
	poke();
	return pass_up(ev);
}

bool Tdl::Page::is_covered() const
{
	return !m_stack || m_stack->m_first != this;
}

void Tdl::Page::refresh(const Rect *r)
{
	if (!is_covered() && !m_stack->m_blank)
		do_draw(r);
}

Tdl::PageStack::PageStack(Display *disp, uint32_t autoblank, EventReceiver *up)
	: EventReceiver(up),
	  m_disp(disp),
	  m_first(nullptr),
	  m_blank_target(TimeStamp::timeout_ms(autoblank * 1000)),
	  m_autoblank(autoblank),
	  m_contrast_normal(255),
	  m_contrast_blanked(0),
	  m_blank(false),
	  m_autodim(false),
	  m_dimmed(false)
{
	if (!s_def_stack)
		s_def_stack = this;
}

Tdl::PageStack::~PageStack()
{
	if (s_def_stack == this)
		s_def_stack = nullptr;
}

void Tdl::PageStack::set_default()
{
	s_def_stack = this;
}

void Tdl::PageStack::set_autoblank(uint32_t seconds)
{
	uint32_t old_ab = m_autoblank;
	m_autoblank = seconds;
	if (old_ab == 0)
		recalc_blank();
	if (!seconds)
		unblank();
}


void Tdl::PageStack::set_autodim(bool on)
{
	m_autodim = on;
	if (!on && m_dimmed)
		unblank();
}

void Tdl::PageStack::set_contrast(uint8_t normal, uint8_t blanked)
{
	m_contrast_normal = normal;
	m_contrast_blanked = blanked;
	m_disp->set_contrast(m_blank || m_dimmed ? blanked : normal);
}

void Tdl::PageStack::blank()
{
	/* Black on any display, at the blanked contrast (0 turns the panel
	 * off)
	 */
	m_blank = true;
	m_disp->clear();
	m_disp->refresh();
	m_disp->set_contrast(m_contrast_blanked);

	/* Tell the pages, from the top down. The next one is taken
	 * first: one that pops itself is deleted.
	 */
	for (Page *p = m_first; p; ) {
		Page *next = p->m_next;
		p->blanked();
		p = next;
	}
}

void Tdl::PageStack::unblank()
{
	/* Drawn before the panel comes back on, so it shows nothing stale */
	m_blank = false;
	m_dimmed = false;
	if (m_first)
		m_first->do_draw();
	m_disp->set_contrast(m_contrast_normal);
}


void Tdl::PageStack::push_page(Page *page)
{
	Page *below = m_first;

	page->m_next = below;
	m_first = page;
	if (below)
		below->covered();
	if (!m_blank)
		page->do_draw();
}

void Tdl::PageStack::pop_page(Page *page)
{
	/* Only the top page can be popped */
	TDL_ASSERT(page == m_first);
	m_first = page->m_next;
	if (m_first)
		m_first->uncovered();
}

void Tdl::PageStack::set_pages_fonts(Font *title_font, Font *item_font)
{
	for (Page *p = m_first; p; p = p->m_next)
		p->set_fonts(title_font, item_font);
	if (m_first)
		m_first->refresh();
}

bool Tdl::PageStack::event(const event_t &ev)
{
	if (m_first)
		return m_first->event(ev);
	return pass_up(ev);
}

void Tdl::PageStack::poll()
{
	if (m_first)
		m_first->tick();
	if (!m_autoblank || m_blank || m_dimmed || !m_blank_target.reached())
		return;
	if (m_autodim) {
		m_dimmed = true;
		m_disp->set_contrast(m_contrast_blanked);
	} else {
		blank();
	}
}
	
/* A dimmed page stays drawn, so ending a dim only needs the normal
 * contrast back. Return false then, so that the key acts on the page the
 * user could still see.
 */
bool Tdl::PageStack::poke()
{
	if (m_autoblank)
		recalc_blank();
	if (m_dimmed) {
		m_dimmed = false;
		m_disp->set_contrast(m_contrast_normal);
		return false;
	}
	if (!m_blank)
		return false;
	unblank();
	return true;
}
