/*
 * The Wi-Fi network's information (netinfo.h)
 */
#include <cstring>

#include "tdl_common.h"

#include "elap.h"
#include "ddp.h"
#include "rtmp.h"
#include "zip.h"
#include "eth_dev.h"
#include "netinfo.h"

using namespace Tdl;

namespace At {

	NetInfo::NetInfo(SkbPool *pool, Aarp::Resolver *aarp)
		: m_pool(pool), m_aarp(aarp), m_mac(), m_state(State_Off),
		  m_lo(STARTUP_LO), m_hi(STARTUP_HI), m_zone(), m_mcast(),
		  m_mcast_joined(false), m_tries(0), m_next_us(0), m_router(false),
		  m_router_addr(), m_router_mac(), m_router_lo(0),
		  m_router_hi(0), m_router_heard_us(0)
	{
	}

	void NetInfo::start(const uint8_t mac[6], uint64_t now)
	{
		memcpy(m_mac, mac, 6);
		m_lo = STARTUP_LO;
		m_hi = STARTUP_HI;
		m_zone[0] = 0;
		m_router = false;
		m_aarp->set_range(m_lo, m_hi);
		m_aarp->add_eth_addr(Aarp::Resolver::BOX, NodeAddr(), now);
		m_state = State_Probing;
	}

	void NetInfo::stop()
	{
		if (m_mcast_joined)
			EthDev::multicast(m_mcast, false);
		m_mcast_joined = false;
		m_state = State_Off;
	}

	/* Send GetNetInfo from now on, GNI_TRIES times */
	void NetInfo::ask(uint64_t now)
	{
		m_state = State_Asking;
		m_tries = 0;
		m_next_us = now;
	}

	/* Broadcast a GetNetInfo for no zone in particular, from the box's address, to the
	 * routers' ZIP sockets
	 */
	void NetInfo::send_gni()
	{
		if (m_aarp->eth_addr_state(Aarp::Resolver::BOX) != Aarp::Resolver::State_Held)
			return;

		Skb *skb = m_pool->alloc();

		if (!skb)
			return;
		skb->reset(HEADROOM);

		Zip::GetNetInfo *g = (Zip::GetNetInfo *)skb->put(sizeof(Zip::GetNetInfo) + 1);

		g->function = Zip_GetNetInfo;
		g->flags = 0;
		g->start = 0;
		g->end = 0;
		((uint8_t *)(g + 1))[0] = 0;		/* the zone name: none */

		SockAddr dst = { NodeAddr(NET_ANY, NODE_BROADCAST), Socket_Zip };
		SockAddr src = { m_aarp->eth_addr(Aarp::Resolver::BOX), Socket_Zip };

		Ddp::push_long(skb, dst, src, Ddp_Zip);
		Elap::push(skb, Elap::BROADCAST, m_mac, Elap_Ddp);
		EthDev::send(skb);
	}

	/* Use lo-hi from now on, and take an address in it if the box's lies outside: on a
	 * network of the range at random, which makes landing on a machine the probes miss
	 * less likely, with the same node ID. Tell the Resolver the router's address first,
	 * so that the box doesn't try to take it.
	 */
	void NetInfo::take_range(uint16_t lo, uint16_t hi, uint64_t now)
	{
		NodeAddr box_addr = m_aarp->eth_addr(Aarp::Resolver::BOX);

		m_lo = lo;
		m_hi = hi;
		m_aarp->set_range(lo, hi);
		if (m_router)
			m_aarp->glean(m_router_addr, m_router_mac, now);
		if (box_addr.net() >= lo && box_addr.net() <= hi) {
			m_state = State_Ready;
			return;
		}
		uint16_t net = lo + rand32() % (hi - lo + 1u);

		m_aarp->add_eth_addr(Aarp::Resolver::BOX, NodeAddr(net, box_addr.node()), now);
		m_state = State_Moving;
	}

	bool NetInfo::input(const uint8_t src[6], Skb *skb, uint64_t now)
	{
		const Ddp::Long *h = (const Ddp::Long *)skb->data();
		const uint8_t *p = skb->data() + sizeof(Ddp::Long);
		const uint8_t *end = skb->data() + skb->len();

		if (m_state == State_Off)
			return false;
		if (h->type == Ddp_Rtmp && h->dsock == Socket_Rtmp) {
			rtmp(src, p, end, now);
			return true;
		}
		if (h->type == Ddp_Zip && h->dsock == Socket_Zip && p < end &&
		    p[0] == Zip_GetNetInfoReply) {
			gni_reply(src, h, p, end, now);
			return true;
		}
		return false;
	}

	/* RTMP Data (or a Response): the router, at src, and its network's range, the first
	 * tuple's
	 */
	void NetInfo::rtmp(const uint8_t src[6], const uint8_t *p, const uint8_t *end,
			   uint64_t now)
	{
		const Rtmp::Header *rh = (const Rtmp::Header *)p;
		Rtmp::Route r;

		if (end - p < (long)sizeof(Rtmp::Header) || rh->id_len != 8)
			return;
		if (!Rtmp::next_route(p + sizeof(Rtmp::Header), end, &r) || !r.extended ||
		    r.distance != 0)
			return;

		bool was = m_router;

		m_router = true;
		m_router_addr = NodeAddr(rh->net, rh->id);
		memcpy(m_router_mac, src, 6);
		m_router_lo = r.start;
		m_router_hi = r.end;
		m_router_heard_us = now;

		/* A router new to the box, or another range: what is the network now? */
		if (m_state == State_Ready && (!was || r.start != m_lo || r.end != m_hi))
			ask(now);
	}

	/* A GetNetInfo Reply, from a router at src: take it if it is for the box, or a
	 * broadcast one for a request like the box's, with no zone
	 */
	void NetInfo::gni_reply(const uint8_t src[6], const Ddp::Long *h, const uint8_t *p,
				const uint8_t *end, uint64_t now)
	{
		const Zip::GetNetInfo *g = (const Zip::GetNetInfo *)p;

		if (m_state != State_Asking || end - p < (long)sizeof(Zip::GetNetInfo))
			return;

		const uint8_t *zone = p + sizeof(Zip::GetNetInfo);
		const uint8_t *q = next_name(zone, end);

		if (!q)
			return;
		if (h->dnode == NODE_BROADCAST ? zone[0] != 0 :
		    h->dst() != m_aarp->eth_addr(Aarp::Resolver::BOX))
			return;

		/* The multicast address, then the default zone when the asked one is invalid */
		const uint8_t *mcast = nullptr;

		if (q >= end || (q[0] != 0 && q[0] != 6) || end - q - 1 < q[0])
			return;
		if (q[0] == 6)
			mcast = q + 1;
		q += 1 + q[0];
		if (g->flags & Zip::GNI_ZONE_INVALID) {
			zone = q;
			if (!next_name(zone, end))
				return;
		}
		if (g->start > g->end || g->start == 0)
			return;

		memcpy(m_zone, zone, 1 + zone[0]);
		m_router = true;
		m_router_addr = h->src();
		memcpy(m_router_mac, src, 6);
		m_router_lo = g->start;
		m_router_hi = g->end;
		m_router_heard_us = now;
		if (g->flags & Zip::GNI_USE_BROADCAST)
			mcast = nullptr;
		if (m_mcast_joined && (!mcast || memcmp(mcast, m_mcast, 6))) {
			EthDev::multicast(m_mcast, false);
			m_mcast_joined = false;
		}
		if (mcast && !m_mcast_joined) {
			memcpy(m_mcast, mcast, 6);
			m_mcast_joined = EthDev::multicast(m_mcast, true);
		}
		take_range(g->start, g->end, now);
	}

	void NetInfo::poll(uint64_t now)
	{
		bool held = m_aarp->eth_addr_state(Aarp::Resolver::BOX) ==
			    Aarp::Resolver::State_Held;

		if (m_router && now - m_router_heard_us >= ROUTER_AGE_US)
			m_router = false;

		switch (m_state) {
		case State_Off:
		case State_Ready:
			break;
		case State_Probing:
			if (held)
				ask(now);
			break;
		case State_Asking:
			if (now < m_next_us)
				break;
			if (m_tries < GNI_TRIES) {
				send_gni();
				m_tries++;
				m_next_us = now + GNI_EVERY_US;
			} else if (m_router) {
				/* A router, but no answer: its range, with no zone */
				take_range(m_router_lo, m_router_hi, now);
			} else {
				m_state = State_Ready;
			}
			break;
		case State_Moving:
			if (held)
				m_state = State_Ready;
			break;
		}
	}

} /* namespace At */
