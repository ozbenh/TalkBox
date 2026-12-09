/*
 * The routes on Wi-Fi, and the cable's network number (routes.h)
 */
#include <cstring>

#include "tdl_common.h"

#include "elap.h"
#include "ddp.h"
#include "rtmp.h"
#include "eth_dev.h"
#include "routes.h"

using namespace Tdl;

namespace At {

	Routes::Routes(SkbPool *pool, Aarp::Resolver *aarp, NetInfo *info)
		: m_pool(pool), m_aarp(aarp), m_info(info), m_mac(), m_state(State_Off),
		  m_routes(), m_count(0), m_cable_net(0), m_tries(0), m_next_us(0),
		  m_answered(false), m_heard_us(0)
	{
	}

	void Routes::start(const uint8_t mac[6])
	{
		memcpy(m_mac, mac, 6);
		m_count = 0;
		m_cable_net = 0;
		m_state = State_Off;
	}

	void Routes::stop()
	{
		m_cable_net = 0;
		m_state = State_Off;
	}

	void Routes::ask(uint64_t now)
	{
		if (m_info->lo() <= NET_TOP)
			add(m_info->lo(), m_info->hi());
		if (!m_info->router()) {
			known();
			return;
		}
		m_state = State_Asking;
		m_tries = 0;
		m_next_us = now;
		m_answered = false;
	}

	/* Ask the router for its whole table, from the box's RTMP socket to its own */
	void Routes::send_rdr()
	{
		if (m_aarp->eth_addr_state(Aarp::Resolver::BOX) != Aarp::Resolver::State_Held)
			return;

		Skb *skb = m_pool->alloc();

		if (!skb)
			return;
		skb->reset(HEADROOM);
		skb->put(1)[0] = Rtmp_RdrNoSplit;

		SockAddr dst = { m_info->router_addr(), Socket_Rtmp };
		SockAddr src = { m_aarp->eth_addr(Aarp::Resolver::BOX), Socket_Rtmp };

		Ddp::push_long(skb, dst, src, Ddp_RtmpRequest);
		Elap::push(skb, m_info->router_mac(), m_mac, Elap_Ddp);
		EthDev::send(skb);
	}

	bool Routes::input(Skb *skb, uint64_t now)
	{
		const Ddp::Long *h = (const Ddp::Long *)skb->data();
		const uint8_t *p = skb->data() + sizeof(Ddp::Long);
		const uint8_t *end = skb->data() + skb->len();
		const Rtmp::Header *rh = (const Rtmp::Header *)p;
		Rtmp::Route r;

		if (m_state == State_Off || h->type != Ddp_Rtmp || h->dsock != Socket_Rtmp)
			return false;
		if (end - p < (long)sizeof(Rtmp::Header) || rh->id_len != 8)
			return true;
		for (p += sizeof(Rtmp::Header); (p = Rtmp::next_route(p, end, &r)); )
			add(r.start, r.end);
		if (m_state == State_Asking && h->src() == m_info->router_addr()) {
			m_answered = true;
			m_heard_us = now;
		}
		return true;
	}

	/* Keep start-end, unless the table has it or is full, and give up the cable's
	 * number if the route holds it
	 */
	void Routes::add(uint16_t start, uint16_t end)
	{
		bool have = false;

		if (start > end)
			return;
		for (unsigned int i = 0; i < m_count && !have; i++)
			have = m_routes[i].start == start && m_routes[i].end == end;
		if (!have && m_count < MAX)
			m_routes[m_count++] = { start, end };
		if (m_cable_net && m_cable_net >= start && m_cable_net <= end)
			pick();
	}

	void Routes::known()
	{
		m_state = State_Known;
		if (!m_cable_net)
			pick();
	}

	/* Pick the cable's number: at random, until one lies in no route and next to none */
	void Routes::pick()
	{
		uint16_t net = 0;

		for (unsigned int tries = 0; tries < 1000; tries++) {
			bool near = false;

			net = 1 + rand32() % NET_TOP;
			for (unsigned int i = 0; i < m_count && !near; i++)
				near = net + 1 >= m_routes[i].start && net <= m_routes[i].end + 1;
			if (!near)
				break;
		}
		m_cable_net = net;
	}

	void Routes::poll(uint64_t now)
	{
		if (m_state != State_Asking)
			return;
		if (m_answered) {
			if (now - m_heard_us >= QUIET_US)
				known();
			return;
		}
		if (now < m_next_us)
			return;
		if (m_tries < RDR_TRIES) {
			send_rdr();
			m_tries++;
			m_next_us = now + RDR_EVERY_US;
		} else {
			known();
		}
	}

} /* namespace At */
