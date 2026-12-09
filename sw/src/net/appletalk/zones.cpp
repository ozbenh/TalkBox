/*
 * The internet's zones (zones.h)
 */
#include <cstring>

#include "tdl_common.h"

#include "elap.h"
#include "ddp.h"
#include "atp.h"
#include "zip.h"
#include "eth_dev.h"
#include "zones.h"

using namespace Tdl;

namespace At {

	ZoneList::ZoneList(SkbPool *pool, Aarp::Resolver *aarp, NetInfo *info)
		: m_pool(pool), m_aarp(aarp), m_info(info), m_mac(), m_state(State_Off),
		  m_names(), m_len(0), m_count(0), m_tid(0), m_tries(0), m_next_us(0)
	{
	}

	void ZoneList::start(const uint8_t mac[6])
	{
		memcpy(m_mac, mac, 6);
		m_len = 0;
		m_count = 0;
		m_tid = rand32();
		m_state = State_Off;
	}

	void ZoneList::stop()
	{
		m_len = 0;
		m_count = 0;
		m_state = State_Off;
	}

	void ZoneList::ask(uint64_t now)
	{
		m_len = 0;
		m_count = 0;
		if (!m_info->router()) {
			m_state = State_Known;
			return;
		}
		m_state = State_Asking;
		request(now);
	}

	/* Ask for the zones after those the list holds, with a new transaction, from now */
	void ZoneList::request(uint64_t now)
	{
		m_tid++;
		m_tries = 0;
		m_next_us = now;
	}

	/* Send the request: an ATP request for one response packet, with GetZoneList and
	 * the first zone wanted in its user bytes
	 */
	void ZoneList::send()
	{
		if (m_aarp->eth_addr_state(Aarp::Resolver::BOX) != Aarp::Resolver::State_Held)
			return;

		Skb *skb = m_pool->alloc();

		if (!skb)
			return;
		skb->reset(HEADROOM);

		Zip::AtpUser u;

		u.function = Zip_GetZoneList;
		u.zero = 0;
		u.index = m_count + 1;
		Atp::push(skb, Atp::TREQ, 0x01, m_tid, (const uint8_t *)&u);

		SockAddr dst = { m_info->router_addr(), Socket_Zip };
		SockAddr src = { m_aarp->eth_addr(Aarp::Resolver::BOX), SOCKET };

		Ddp::push_long(skb, dst, src, Ddp_Atp);
		Elap::push(skb, m_info->router_mac(), m_mac, Elap_Ddp);
		EthDev::send(skb);
	}

	bool ZoneList::input(Skb *skb, uint64_t now)
	{
		const Ddp::Long *h = (const Ddp::Long *)skb->data();

		if (m_state != State_Asking || h->type != Ddp_Atp || h->dsock != SOCKET)
			return false;
		if (h->dst() != m_aarp->eth_addr(Aarp::Resolver::BOX) ||
		    skb->len() < sizeof(Ddp::Long) + sizeof(Atp::Header))
			return false;

		const Atp::Header *a = (const Atp::Header *)(h + 1);

		if ((a->ctl & Atp::FUNCTION_MASK) != Atp::TRESP || a->tid != m_tid)
			return false;

		const Zip::AtpUser *u = (const Zip::AtpUser *)a->user;
		const uint8_t *first = (const uint8_t *)(a + 1);
		const uint8_t *end = skb->data() + skb->len();
		const uint8_t *p = first;
		unsigned int n = u->index;

		/* Every name must be whole, or the response is bad */
		for (unsigned int i = 0; i < n; i++)
			if (!(p = next_name(p, end)))
				return true;

		/* Keep the names that fit */
		for (p = first; n && m_len + 1 + p[0] <= BYTES; n--) {
			memcpy(m_names + m_len, p, 1 + p[0]);
			m_len += 1 + p[0];
			m_count++;
			p += 1 + p[0];
		}
		if (n || u->function || !u->index)
			m_state = State_Known;
		else
			request(now);
		return true;
	}

	void ZoneList::poll(uint64_t now)
	{
		if (m_state != State_Asking || now < m_next_us)
			return;
		if (m_tries < TRIES) {
			send();
			m_tries++;
			m_next_us = now + EVERY_US;
		} else {
			m_state = State_Known;
		}
	}

} /* namespace At */
