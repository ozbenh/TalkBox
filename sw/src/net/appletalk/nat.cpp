/*
 * The NAT between the cable and Ethernet (nat.h)
 */
#include <cstdio>
#include <cstring>

#include "tdl_common.h"

#include "log_subsystems.h"

#include "net/localtalk/llap.h"
#include "elap.h"
#include "ddp.h"
#include "nbp.h"
#include "atp.h"
#include "afp.h"
#include "eth_dev.h"
#include "cable_port.h"
#include "nat.h"

using namespace Tdl;

namespace At {

	/* Slot i's Ethernet address is the Resolver's entry 1 + i */
	static inline unsigned int entry(unsigned int i)
	{
		return 1 + i;
	}

	Nat::Nat(Lt::Engine *engine, Aarp::Resolver *aarp, const NetInfo *info,
		 const Routes *routes, const CablePort *cable)
		: m_engine(engine), m_aarp(aarp), m_info(info), m_routes(routes),
		  m_cable(cable), m_on(false), m_info_filter(true), m_mac(), m_slots(), m_stats()
	{
	}

	void Nat::start(const uint8_t mac[6])
	{
		memcpy(m_mac, mac, 6);
		for (Slot &s : m_slots)
			s = Slot();
		m_stats = Stats();
		m_on = true;
	}

	void Nat::stop()
	{
		for (unsigned int i = 0; i < SLOTS; i++) {
			if (m_slots[i].cable_addr.value())
				m_aarp->remove_eth_addr(entry(i));
			m_slots[i] = Slot();
		}
		m_on = false;
	}

	Nat::Slot *Nat::find_cable(uint8_t node)
	{
		for (Slot &s : m_slots) {
			if (s.cable_addr.value() && s.cable_addr.node() == node)
				return &s;
		}
		return nullptr;
	}

	Nat::Slot *Nat::find_eth(NodeAddr addr)
	{
		for (Slot &s : m_slots) {
			if (s.eth_addr.value() && s.eth_addr == addr)
				return &s;
		}
		return nullptr;
	}

	void Nat::seen(uint8_t node, uint64_t now)
	{
		if (!m_on || !m_cable->routing() || find_cable(node))
			return;
		for (unsigned int i = 0; i < SLOTS; i++) {
			Slot *s = &m_slots[i];

			if (s->cable_addr.value())
				continue;

			NodeAddr box = m_aarp->eth_addr(Aarp::Resolver::BOX);

			s->cable_addr = NodeAddr(m_routes->cable_net(), node);
			s->eth_addr = NodeAddr();
			m_aarp->add_eth_addr(entry(i), NodeAddr(box.net(), node), now);
			return;
		}
	}

	/* Count a drop in *count, free skb, and say the NAT took it */
	bool Nat::drop(Skb *skb, uint32_t *count)
	{
		(*count)++;
		skb->free();
		return true;
	}

	/* Log a datagram the NAT forwards at the debug level, dir saying which way, with
	 * ATP's function, bitmap or number, TID and first user byte (ASP's function)
	 */
	static void trace(const char *dir, const Ddp::Long *h)
	{
		const Atp::Header *a = (const Atp::Header *)(h + 1);
		unsigned int len = h->length();
		char atp[64] = "";

		if (!Tdl::Log::shows(LogSub_Nat, Tdl::Log::Level_Debug))
			return;
		if (h->type == Ddp_Atp && len >= sizeof(Ddp::Long) + sizeof(Atp::Header)) {
			static const char *const fn[] = { "?", "TReq", "TResp", "TRel" };

			snprintf(atp, sizeof(atp), " %s%s%s seq %02x tid %u user0 %u",
				 fn[a->ctl >> 6], a->ctl & Atp::XO ? " XO" : "",
				 a->ctl & Atp::EOM ? " EOM" : "", a->seq, (unsigned)a->tid,
				 a->user[0]);
		}
		tlog_debug(LogSub_Nat, "%s %u.%u:%u -> %u.%u:%u type %u len %u%s", dir,
			   (unsigned)h->snet, h->snode, h->ssock, (unsigned)h->dnet, h->dnode,
			   h->dsock, h->type, len, atp);
	}

	/* Remember s's ASP GetStatus, if h is one, for status_answer() */
	void Nat::status_request(Slot *s, const Ddp::Long *h)
	{
		const Atp::Header *a = (const Atp::Header *)(h + 1);

		if (h->type != Ddp_Atp || h->length() < sizeof(Ddp::Long) + sizeof(Atp::Header) ||
		    (a->ctl & Atp::FUNCTION_MASK) != Atp::TREQ || a->user[0] != Asp_GetStatus)
			return;
		s->status_tid = a->tid;
		s->status_sock = h->ssock;
	}

	/* If h answers s's ASP GetStatus and the filter is on, keep only the AppleTalk
	 * addresses and the versions up to AFP 2.1 in its server info
	 */
	void Nat::status_answer(Slot *s, Ddp::Long *h)
	{
		const Atp::Header *a = (const Atp::Header *)(h + 1);
		uint8_t *end = (uint8_t *)h + h->length();

		if (!m_info_filter || !s->status_sock || h->type != Ddp_Atp ||
		    h->length() < sizeof(Ddp::Long) + sizeof(Atp::Header) ||
		    (a->ctl & Atp::FUNCTION_MASK) != Atp::TRESP || a->seq != 0 ||
		    h->dsock != s->status_sock || a->tid != s->status_tid)
			return;

		unsigned int n = Afp::remove_ip_addrs((uint8_t *)(a + 1), end);
		unsigned int v = Afp::trim_versions((uint8_t *)(a + 1), end);

		tlog_debug(LogSub_Nat, "server info for node %u: %u IP addresses and %u versions "
			   "removed", s->cable_addr.node(), n, v);
	}

	/* Add a hop to the datagram, or return false if it has the most already */
	static bool hop(Ddp::Long *h)
	{
		if (h->hops() >= Ddp::HOPS_MAX)
			return false;
		h->len = (uint16_t)(h->len + (1u << Ddp::HOPS_SHIFT));
		return true;
	}

	/* Send skb, a datagram from its long header, to node on the cable, from the box */
	void Nat::to_cable(Skb *skb, uint8_t node)
	{
		uint8_t *llap = skb->push(3);

		llap[Lt::HDR_DST] = node;
		llap[Lt::HDR_SRC] = m_engine->node();
		llap[Lt::HDR_TYPE] = Lt::Llap_DdpLong;
		m_engine->send(skb);
	}

	bool Nat::from_cable(Skb *skb, uint8_t node)
	{
		Ddp::Long *h = (Ddp::Long *)skb->data();
		NodeAddr dst = h->dst();

		if (!m_on || !m_cable->routing() || dst.net() == NET_ANY ||
		    dst.net() == m_routes->cable_net())
			return false;

		Slot *s = find_cable(node);

		trace("cable>", h);
		if (!s)
			return drop(skb, &m_stats.no_slot);
		if (!s->eth_addr.value())
			return drop(skb, &m_stats.probing);
		if (!hop(h))
			return drop(skb, &m_stats.hops);
		h->set_src(s->eth_addr);
		status_request(s, h);
		if (h->type == Ddp_Nbp)
			rewrite_tuples((uint8_t *)(h + 1), skb->data() + skb->len());

		/* For a machine on the cable, through its Ethernet address: back on the
		 * cable
		 */
		Slot *t = find_eth(dst);

		if (t) {
			h->set_dst(t->cable_addr);
			Ddp::update_checksum(h);
			to_cable(skb, t->cable_addr.node());
			m_stats.turned++;
			return true;
		}
		Ddp::update_checksum(h);

		const uint8_t *mac;

		if (dst == m_aarp->eth_addr(Aarp::Resolver::BOX))
			return drop(skb, &m_stats.no_route);
		if (dst.net() >= m_info->lo() && dst.net() <= m_info->hi()) {
			mac = m_aarp->resolve(dst);
			if (!mac)
				return drop(skb, &m_stats.no_aarp);
		} else if (m_info->router()) {
			mac = m_info->router_mac();
		} else {
			return drop(skb, &m_stats.no_route);
		}
		Elap::push(skb, mac, m_mac, Elap_Ddp);
		EthDev::send(skb);
		m_stats.to_eth++;
		return true;
	}

	/* In the NBP packet from p to end, give each tuple with a slot's cable address the
	 * slot's Ethernet address
	 */
	void Nat::rewrite_tuples(uint8_t *p, const uint8_t *end)
	{
		const Nbp::Header *nh = (const Nbp::Header *)p;
		unsigned int count;
		Nbp::Tuple t;

		if (end - p < (long)sizeof(Nbp::Header))
			return;
		count = nh->count();
		p += sizeof(Nbp::Header);
		while (count-- && (p = Nbp::next_tuple(p, end, &t))) {
			NodeAddr a = t.head->addr();
			Slot *s;

			if (a.net() != NET_ANY && a.net() != m_routes->cable_net())
				continue;
			s = find_cable(a.node());
			if (s && s->eth_addr.value())
				t.head->set_addr(s->eth_addr);
		}
	}

	bool Nat::lookup(Skb *skb, uint8_t node, uint8_t sock)
	{
		uint8_t *p = skb->data();
		uint8_t *end = p + skb->len();
		const Nbp::Header *nh = (const Nbp::Header *)p;
		Nbp::Tuple t;

		if (!m_on || !m_cable->routing() || skb->len() < sizeof(Nbp::Header) ||
		    nh->function() != Nbp_BrRq || nh->count() != 1 ||
		    Nbp::next_tuple(p + sizeof(Nbp::Header), end, &t) != end)
			return false;

		Slot *s = find_cable(node);

		if (!s)
			return drop(skb, &m_stats.no_slot);
		if (!s->eth_addr.value())
			return drop(skb, &m_stats.probing);
		rewrite_tuples(p, end);

		/* The zone, the packet's last name: the network's for "*" (or none), which
		 * the router needs; "*" without a router
		 */
		static const uint8_t ANY_ZONE[] = "*";
		const uint8_t *zone = m_info->router() ? m_info->zone() : ANY_ZONE;
		bool any = t.zone[0] == 0 || (t.zone[0] == 1 && t.zone[1] == '*');

		if (zone[0] && (any || !m_info->router())) {
			skb->trim(t.zone - p);
			memcpy(skb->put(1 + zone[0]), zone, 1 + zone[0]);
		}

		SockAddr src = { s->eth_addr, sock };
		SockAddr dst;
		const uint8_t *mac;

		if (m_info->router()) {
			dst = { m_info->router_addr(), Socket_Nbp };
			mac = m_info->router_mac();
		} else {
			((Nbp::Header *)p)->ctl = Nbp_LkUp << 4 | 1;
			dst = { NodeAddr(NET_ANY, NODE_BROADCAST), Socket_Nbp };
			mac = Elap::BROADCAST;
		}
		Ddp::push_long(skb, dst, src, Ddp_Nbp);
		Elap::push(skb, mac, m_mac, Elap_Ddp);
		EthDev::send(skb);
		m_stats.lookups_to_eth++;
		return true;
	}

	/* A lookup broadcast on Ethernet, skb's data at its long header: broadcast it on
	 * the cable. Return false if it isn't one.
	 */
	bool Nat::eth_lookup(Skb *skb)
	{
		Ddp::Long *h = (Ddp::Long *)skb->data();
		const Nbp::Header *nh = (const Nbp::Header *)(h + 1);

		if (h->dnode != NODE_BROADCAST || h->type != Ddp_Nbp ||
		    h->dsock != Socket_Nbp ||
		    skb->len() < sizeof(Ddp::Long) + sizeof(Nbp::Header) ||
		    nh->function() != Nbp_LkUp || !m_cable->routing())
			return false;
		if (!hop(h))
			return drop(skb, &m_stats.hops);
		h->set_dst(NodeAddr(m_routes->cable_net(), NODE_BROADCAST));
		Ddp::update_checksum(h);
		to_cable(skb, NODE_BROADCAST);
		m_stats.lookups_to_cable++;
		return true;
	}

	bool Nat::from_eth(Skb *skb)
	{
		Ddp::Long *h = (Ddp::Long *)skb->data();
		Slot *s;

		if (!m_on)
			return false;
		if (!(s = find_eth(h->dst())))
			return eth_lookup(skb);
		trace("<eth  ", h);
		if (!m_cable->routing())
			return drop(skb, &m_stats.no_route);
		if (!hop(h))
			return drop(skb, &m_stats.hops);
		h->set_dst(s->cable_addr);
		status_answer(s, h);
		Ddp::update_checksum(h);
		to_cable(skb, s->cable_addr.node());
		m_stats.to_cable++;
		return true;
	}

	void Nat::poll()
	{
		run(TimeStamp::now().get_us());
	}

	void Nat::run(uint64_t now)
	{
		uint16_t net = m_routes->cable_net();

		if (!m_on)
			return;
		for (unsigned int i = 0; i < SLOTS; i++) {
			Slot *s = &m_slots[i];

			if (!s->cable_addr.value())
				continue;

			NodeAddr eth;

			if (m_aarp->eth_addr_state(entry(i)) == Aarp::Resolver::State_Held)
				eth = m_aarp->eth_addr(entry(i));
			if (eth.value() && eth != s->eth_addr)
				tlog_info(LogSub_Nat, "slot: cable node %u is %u.%u",
					  s->cable_addr.node(), eth.net(), eth.node());
			s->eth_addr = eth;
			if (net)
				s->cable_addr = NodeAddr(net, s->cable_addr.node());
		}
	}

} /* namespace At */
