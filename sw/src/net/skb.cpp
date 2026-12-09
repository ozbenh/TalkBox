/*
 * Network buffers (skb.h)
 */
#include "tdl_core.h"

#include "skb.h"

using namespace Tdl;

Skb::Skb()
	: status(Status_Sent), src_ip(0), src_port(0), m_pool(nullptr), m_off(0), m_len(0)
{
}

void Skb::reset(unsigned int off)
{
	TDL_ASSERT(off <= SIZE);
	m_off = off;
	m_len = 0;
	status = Status_Sent;
	src_ip = 0;
	src_port = 0;
}

uint8_t *Skb::push(unsigned int n)
{
	TDL_ASSERT(n <= m_off);
	m_off -= n;
	m_len += n;
	return data();
}

void Skb::pull(unsigned int n)
{
	TDL_ASSERT(n <= m_len);
	m_off += n;
	m_len -= n;
}

uint8_t *Skb::put(unsigned int n)
{
	uint8_t *p = data() + m_len;

	TDL_ASSERT(n <= tailroom());
	m_len += n;
	return p;
}

void Skb::trim(unsigned int len)
{
	if (len < m_len)
		m_len = len;
}

void Skb::free()
{
	m_pool->m_returned.push(this);
}

void SkbQueue::push(Skb *skb)
{
	Core::irq_state_t s = Core::mask();

	m_queue.push(skb);
	Core::unmask(s);
}

SkbPool::SkbPool(unsigned int count, unsigned int reserve)
	: m_skbs(new Skb[count]), m_free(), m_nfree(count), m_reserve(reserve), m_returned()
{
	for (unsigned int i = 0; i < count; i++) {
		m_skbs[i].m_pool = this;
		m_free.add_tail(&m_skbs[i]);
	}
}

void SkbPool::drain()
{
	Skb *skb;

	while ((skb = m_returned.pop())) {
		m_free.add_tail(skb);
		m_nfree++;
	}
}

Skb *SkbPool::get()
{
	Skb *skb = m_free.remove_head();

	m_nfree--;
	skb->reset(0);
	return skb;
}

Skb *SkbPool::alloc_rx()
{
	drain();
	if (m_nfree <= m_reserve)
		return nullptr;
	return get();
}

Skb *SkbPool::alloc()
{
	drain();
	if (!m_nfree)
		return nullptr;
	return get();
}

unsigned int SkbPool::available()
{
	drain();
	return m_nfree;
}
