/*
 * A ring of variable-length records (tdl_shared_ring.h)
 */
#include <cstring>

#include "tdl_shared_ring.h"

using namespace Tdl;

Tdl::SharedRing::SharedRing(void *buf, unsigned int size)
	: m_buf((uint8_t *)buf), m_size(size), m_head(0), m_tail(0), m_used(0), m_head_seq(0),
	  m_tail_seq(0), m_refused(0)
{
	TDL_ASSERT(!(size & 3) && size >= 64 && size <= 65536);
	TDL_ASSERT(!((uintptr_t)buf & 3));
}

/* Drop the record or the wrap marker at the head, as a read would. Return false, dropping
 * nothing, if the record isn't complete yet. With the lock held.
 */
bool Tdl::SharedRing::drop_head()
{
	Header *h = at(m_head);

	if (!__atomic_load_n(&h->done, __ATOMIC_ACQUIRE))
		return false;
	if (h->wrap) {
		m_used -= m_size - m_head;
		m_head = 0;
		return true;
	}
	m_used -= span(h->len);
	m_head += span(h->len);
	if (m_head == m_size)
		m_head = 0;
	m_head_seq++;
	return true;
}

/* Drop the oldest records until n bytes are free. Return false if one in the way isn't
 * complete yet. With the lock held.
 */
bool Tdl::SharedRing::make_room(unsigned int n)
{
	while (m_size - m_used < n)
		if (!drop_head())
			return false;
	return true;
}

/* Return offset, or the beginning if a wrap marker is there. With the lock held. */
unsigned int Tdl::SharedRing::skip_wrap(unsigned int offset)
{
	return at(offset)->wrap ? 0 : offset;
}

bool Tdl::SharedRing::push(const void *a, unsigned int alen, const void *b, unsigned int blen)
{
	unsigned int len = alen + blen;

	if (len > max_len())
		return false;

	unsigned int n = span(len);
	Header *h;

	{
		SpinlockGuardIrq guard(&m_lock);

		/* Not enough room up to the end: a wrap marker fills it. The free space is
		 * then all at the beginning, up to the head.
		 */
		if (m_tail + n > m_size) {
			unsigned int rest = m_size - m_tail;

			if (!make_room(rest))
				goto refuse;
			h = at(m_tail);
			h->len = 0;
			h->wrap = 1;
			h->done = 1;
			h->seq = 0;
			m_used += rest;
			m_tail = 0;
		}
		if (!make_room(n))
			goto refuse;

		/* Reserve it: readers stop here until it's complete */
		h = at(m_tail);
		h->len = (uint16_t)len;
		h->wrap = 0;
		h->done = 0;
		h->seq = m_tail_seq++;
		m_used += n;
		m_tail += n;
		if (m_tail == m_size)
			m_tail = 0;
	}

	/* Fill it without the lock: no one drops or reads it until it's complete */
	memcpy(h + 1, a, alen);
	memcpy((uint8_t *)(h + 1) + alen, b, blen);
	__atomic_store_n(&h->done, 1, __ATOMIC_RELEASE);
	return true;

refuse:
	m_refused.store(m_refused.load(std::memory_order_relaxed) + 1,
			std::memory_order_relaxed);
	return false;
}

void Tdl::SharedRing::cursor_head(Cursor *c)
{
	SpinlockGuardIrq guard(&m_lock);

	c->seq = m_head_seq;
	c->offset = m_head;
}

void Tdl::SharedRing::cursor_tail(Cursor *c)
{
	SpinlockGuardIrq guard(&m_lock);

	c->seq = m_tail_seq;
	c->offset = m_tail;
}

int Tdl::SharedRing::read(Cursor *c, void *buf, unsigned int max, uint32_t *lost)
{
	SpinlockGuardIrq guard(&m_lock);

	/* At the oldest record, or fallen behind it: start from the head. Its offset may be
	 * stale even when c->seq is the head's own, if a wrap marker before it was dropped.
	 */
	if ((int32_t)(c->seq - m_head_seq) <= 0) {
		*lost += m_head_seq - c->seq;
		c->seq = m_head_seq;
		c->offset = m_head;
	}
	if (c->seq == m_tail_seq)
		return -1;

	unsigned int offset = skip_wrap(c->offset);
	Header *h = at(offset);

	if (!__atomic_load_n(&h->done, __ATOMIC_ACQUIRE))
		return -1;

	unsigned int len = h->len;

	TDL_ASSERT(h->seq == c->seq);
	memcpy(buf, h + 1, len < max ? len : max);
	offset += span(len);
	if (offset == m_size)
		offset = 0;
	c->seq++;
	c->offset = offset;
	return (int)len;
}
