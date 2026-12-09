#include "tdl_poll.h"

using namespace Tdl;

Tdl::PollLoop *Tdl::PollLoop::s_def_loop = nullptr;

void Tdl::Poller::attach(PollLoop *loop)
{
	TDL_ASSERT(!m_loop);

	m_loop = loop ? loop : PollLoop::Default();
	TDL_ASSERT(m_loop);
	m_loop->m_pollers.add_tail(this);
}

void Tdl::Poller::detach()
{
	if (!m_loop)
		return;

	/* Leaving while the loop runs: it moves on past us */
	if (m_loop->m_next == this)
		m_loop->m_next = m_loop->m_pollers.next(this);
	m_loop->m_pollers.remove(this);
	m_loop = nullptr;
}

Tdl::PollLoop::PollLoop()
	: m_next(nullptr)
{
	if (!s_def_loop)
		s_def_loop = this;
}

Tdl::PollLoop::~PollLoop()
{
	while (Poller *p = m_pollers.head())
		p->detach();
	if (s_def_loop == this)
		s_def_loop = nullptr;
}

void Tdl::PollLoop::set_default()
{
	s_def_loop = this;
}

void Tdl::PollLoop::poll()
{
	Poller *p = m_pollers.head();

	while (p) {
		m_next = m_pollers.next(p);
		p->poll();
		p = m_next;
	}
	m_next = nullptr;
}
