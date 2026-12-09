/*
 * AARP's packet and the box's Resolver (aarp.h)
 */
#include <cstring>

#include "tdl_common.h"

#include "at.h"
#include "elap.h"
#include "eth_dev.h"
#include "aarp.h"

/* Learn from every AARP request and response, and from DDP frames from the network's
 * range (gleaning). Set it to 0 to learn only from responses to the box and requests for
 * its addresses.
 */
#define AARP_GLEAN	1

using namespace Tdl;

namespace At {

	static const uint16_t HW_ETHERNET = 1;
	static const uint16_t PROTO_APPLETALK = 0x809b;

	const Aarp::Packet *Aarp::check(Skb *skb)
	{
		if (skb->len() < sizeof(Packet))
			return nullptr;

		const Packet *p = (const Packet *)skb->data();

		if (p->hw_type != HW_ETHERNET || p->proto_type != PROTO_APPLETALK ||
		    p->hw_len != 6 || p->proto_len != 4)
			return nullptr;
		skb->trim(sizeof(Packet));
		return p;
	}

	Aarp::Packet *Aarp::put(Skb *skb, AarpFunction function, const uint8_t sha[6],
				NodeAddr spa, const uint8_t tha[6], NodeAddr tpa)
	{
		Packet *p = (Packet *)skb->put(sizeof(Packet));

		p->hw_type = HW_ETHERNET;
		p->proto_type = PROTO_APPLETALK;
		p->hw_len = 6;
		p->proto_len = 4;
		p->function = function;
		memcpy(p->sha, sha, 6);
		p->spa.set(spa);
		memcpy(p->tha, tha, 6);
		p->tpa.set(tpa);
		return p;
	}

	/*
	 * The Resolver
	 */

	/* Node IDs a node may hold on an extended network: 0 and 255 never, 254 is reserved */
	static const uint8_t NODE_MIN = 1;
	static const uint8_t NODE_MAX = 253;

	/* How often the table ages */
	static const uint64_t AGE_EVERY_US = 10000000;

	static const uint8_t NO_MAC[6] = {};

	static inline uint32_t seconds(uint64_t us)
	{
		return (uint32_t)(us / 1000000);
	}

	Aarp::Resolver::Resolver(SkbPool *pool)
		: m_pool(pool), m_mac(), m_lo(0xff00), m_hi(0xfffe), m_table(), m_eth(),
		  m_next_age(0)
	{
	}

	void Aarp::Resolver::start(const uint8_t mac[6])
	{
		memcpy(m_mac, mac, 6);
		m_table.clear();
		for (EthAddr &e : m_eth)
			e.state = State_Free;
	}

	void Aarp::Resolver::set_range(uint16_t lo, uint16_t hi)
	{
		m_lo = lo;
		m_hi = hi;
	}

	void Aarp::Resolver::add_eth_addr(unsigned int i, NodeAddr hint, uint64_t now)
	{
		EthAddr *e = &m_eth[i];

		e->state = State_Free;
		e->addr = hint;
		if (hint.net() < m_lo || hint.net() > m_hi || hint.node() < NODE_MIN ||
		    hint.node() > NODE_MAX || taken(hint))
			pick(e);
		probe(e, now);
	}

	void Aarp::Resolver::remove_eth_addr(unsigned int i)
	{
		m_eth[i].state = State_Free;
	}

	int Aarp::Resolver::find_eth_addr(NodeAddr addr) const
	{
		for (unsigned int i = 0; i < ETH_ADDRS; i++) {
			const EthAddr *e = &m_eth[i];

			if (e->state == State_Held && e->addr == addr)
				return i;
		}
		return -1;
	}

	/* Return whether the box knows that someone holds addr: the table, or one of its
	 * Ethernet addresses
	 */
	bool Aarp::Resolver::taken(NodeAddr addr) const
	{
		if (m_table.find(addr.value()))
			return true;
		for (const EthAddr &e : m_eth) {
			if (e.state != State_Free && e.addr == addr)
				return true;
		}
		return false;
	}

	/* Give e a random address in the range that nobody is known to hold */
	void Aarp::Resolver::pick(EthAddr *e)
	{
		unsigned int nets = m_hi - m_lo + 1;
		NodeAddr addr;

		do {
			uint32_t r = rand32();

			addr = NodeAddr(m_lo + r % nets,
					NODE_MIN + (r >> 16) % (NODE_MAX - NODE_MIN + 1));
		} while (taken(addr) || addr == e->addr);
		e->addr = addr;
	}

	/* Start probing for e's address, from the first probe */
	void Aarp::Resolver::probe(EthAddr *e, uint64_t now)
	{
		e->state = State_Probing;
		e->probes = 0;
		e->next_us = now;
	}

	const uint8_t *Aarp::Resolver::resolve(NodeAddr addr)
	{
		if (addr.node() == NODE_BROADCAST)
			return Elap::BROADCAST;

		const Entry *e = m_table.find(addr.value());

		if (e)
			return e->mac;
		if (m_eth[BOX].state == State_Held)
			send(Aarp_Request, Elap::BROADCAST, m_eth[BOX].addr, NO_MAC, addr);
		return nullptr;
	}

	/* Put addr at mac in the table, or refresh it, unless it is the box's own.
	 * replace says whether a new Ethernet hardware address replaces a known one. With
	 * the table full, make room by dropping the entry heard least recently.
	 */
	void Aarp::Resolver::learn(NodeAddr addr, const uint8_t mac[6], uint64_t now,
				   bool replace)
	{
		if (!addr.value() || !memcmp(mac, m_mac, 6) || find_eth_addr(addr) >= 0)
			return;

		bool added;
		Entry *e = m_table.insert(addr.value(), &added);

		if (!e) {
			uint32_t oldest = 0, when = UINT32_MAX;

			m_table.for_each([&](uint32_t k, Entry &v) {
				if (v.heard_s <= when) {
					when = v.heard_s;
					oldest = k;
				}
			});
			m_table.remove(oldest);
			e = m_table.insert(addr.value(), &added);
		}
		if (added || replace)
			memcpy(e->mac, mac, 6);
		else if (memcmp(e->mac, mac, 6))
			return;
		e->heard_s = seconds(now);
	}

	void Aarp::Resolver::input(const Packet *p, uint64_t now)
	{
		unsigned int function = p->function;
		NodeAddr spa = p->spa.addr(), tpa = p->tpa.addr();

		if (!memcmp(p->sha, m_mac, 6))
			return;

		/* Any packet from the address the box probes for: someone holds it, or
		 * probes for it too
		 */
		for (EthAddr &e : m_eth) {
			if (e.state == State_Probing && e.addr == spa) {
				pick(&e);
				probe(&e, now);
			}
		}

		if (function != Aarp_Probe)
			lost(spa, p->sha, now);

		bool mine = find_eth_addr(tpa) >= 0;

		switch (function) {
		case Aarp_Request:
			if (mine) {
				learn(spa, p->sha, now, true);
				send(Aarp_Response, p->sha, tpa, p->sha, spa);
			} else if (AARP_GLEAN) {
				learn(spa, p->sha, now, true);
			}
			break;
		case Aarp_Response:
			if (!memcmp(p->tha, m_mac, 6) || AARP_GLEAN)
				learn(spa, p->sha, now, true);
			break;
		case Aarp_Probe:
			/* Someone wants an address the box holds: say it's taken */
			if (mine)
				send(Aarp_Response, p->sha, tpa, p->sha, tpa);
			break;
		}
	}

	/* If addr is an address the box holds, and a packet from mac uses it as its source,
	 * the probes missed someone: take another address. The caller then learns the
	 * other machine's.
	 */
	void Aarp::Resolver::lost(NodeAddr addr, const uint8_t mac[6], uint64_t now)
	{
		int i = find_eth_addr(addr);

		if (i < 0 || !memcmp(mac, m_mac, 6))
			return;
		pick(&m_eth[i]);
		probe(&m_eth[i], now);
	}

	void Aarp::Resolver::glean(NodeAddr addr, const uint8_t mac[6], uint64_t now)
	{
		lost(addr, mac, now);
		if (AARP_GLEAN && addr.net() >= m_lo && addr.net() <= m_hi &&
		    addr.node() != NODE_BROADCAST)
			learn(addr, mac, now, false);
	}

	void Aarp::Resolver::poll(uint64_t now)
	{
		for (EthAddr &e : m_eth) {
			if (e.state != State_Probing || now < e.next_us)
				continue;
			if (e.probes == PROBES) {
				e.state = State_Held;
				continue;
			}
			send(Aarp_Probe, Elap::BROADCAST, e.addr, NO_MAC, e.addr);
			e.probes++;
			e.next_us = now + PROBE_US;
		}
		if (now >= m_next_age) {
			uint32_t limit = seconds(now) > AGE_S ? seconds(now) - AGE_S : 0;

			m_table.remove_if([&](uint32_t, Entry &e) {
				return e.heard_s < limit;
			});
			m_next_age = now + AGE_EVERY_US;
		}
	}

	/* Build an AARP packet and send it to dst. Without a free Skb, drop it: every
	 * AARP exchange repeats.
	 */
	void Aarp::Resolver::send(AarpFunction function, const uint8_t *dst, NodeAddr spa,
				  const uint8_t *tha, NodeAddr tpa)
	{
		Skb *skb = m_pool->alloc();

		if (!skb)
			return;
		skb->reset(HEADROOM);
		put(skb, function, m_mac, spa, tha, tpa);
		Elap::push(skb, dst, m_mac, Elap_Aarp);
		EthDev::send(skb);
	}

} /* namespace At */
