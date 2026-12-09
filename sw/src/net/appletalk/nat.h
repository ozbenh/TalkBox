#ifndef __AT_NAT_H
#define __AT_NAT_H

/*
 * The NAT between the cable and Ethernet: it lets the machines on the cable (Macs on
 * LocalTalk) reach the Ethernet network, where the box is the cable's router.
 *
 * Each machine on the cable gets a slot: its cable address (the cable's network, and
 * its LocalTalk node ID) and an Ethernet address, an AppleTalk address on the Ethernet
 * network's range that the box holds for it. The Resolver (aarp.h) takes and keeps the
 * Ethernet address, in its entry 1 + i for slot i, as it does the box's own: probes
 * first, then AARP answers. Machines on Ethernet only ever see the Ethernet address.
 *
 * A slot is made on the first DDP packet from a node ID the NAT doesn't know, once the
 * box is the cable's router (CablePort::routing()): its Ethernet address is taken first
 * on the box's own network, with the machine's node ID. Until the Resolver holds it,
 * about 2 s, the machine's packets for Ethernet are dropped. A slot stays until the NAT
 * stops; with AT_NAT_SLOTS in use, a new machine gets none, and its packets are
 * dropped.
 *
 * From the cable (from_cable()), a datagram for another network: the source becomes the
 * slot's Ethernet address, and the packet goes out on Ethernet, to the machine's
 * hardware address from the AARP cache, or to the router for a network beyond the
 * range. A destination the AARP cache doesn't know: drop it, and the Resolver asks for
 * it (the sender resends). A destination that is a slot's Ethernet address goes back on
 * the cable instead, to that slot's machine, with both addresses translated.
 *
 * From Ethernet (from_eth()), a datagram for a slot's Ethernet address: the destination
 * becomes the slot's cable address, and the packet goes out on the cable, in an LLAP
 * frame with the long header.
 *
 * Name lookups (NBP) carry addresses in their data too: each tuple has the address of a
 * name. In an NBP packet from the cable, a tuple with a slot's cable address (on the
 * cable's network, or network 0, "this network") gets the slot's Ethernet address: the
 * one machines on Ethernet can send to. Then:
 * - A machine on the cable looks a name up by sending a lookup request (BrRq) to its
 *   router, the box (lookup()). The NAT sends it on to the Ethernet router, from the
 *   slot's Ethernet address, with the zone "*" (the asker's own) replaced by the
 *   network's zone, which the router needs. The router sends the lookup to every
 *   network of the zone, and the machines whose name matches answer to the tuple's
 *   address, the slot's: from_eth() takes the answers to the cable. Without a router,
 *   the NAT broadcasts the lookup (LkUp) on Ethernet itself, for zone "*".
 * - A lookup broadcast on Ethernet (from_eth()) goes on the cable, broadcast: it reached
 *   the box through the zone's multicast address or the broadcast, so it is for the
 *   cable's zone too, and the machines there compare the names. A machine's answer
 *   goes back to the asker on Ethernet through from_cable(), which rewrites its tuple.
 *
 * A file server's info, the answer to a Mac's ASP GetStatus, lists the server's IP
 * addresses and AFP versions. With the server info filter on, from_eth() keeps only the
 * AppleTalk addresses and the versions up to AFP 2.1 in it (afp.h): a Mac on the cable
 * can't reach the IP addresses, and AppleShare Client 3.7.4 crashes in AFP 2.2 sessions
 * over AppleTalk.
 *
 * Both ways, the hop count goes up by one (a packet at the most hops is dropped), and a
 * DDP checksum is computed again after the change. The packet stays in its Skb, which
 * goes out on the other side: the headers in front of the datagram change, nothing is
 * copied.
 *
 * The ports hand it what they receive, from one loop, which polls it too.
 */

#include <cstdint>

#include "tdl_poll.h"

#include "net/skb.h"
#include "net/localtalk/engine.h"
#include "at.h"
#include "aarp.h"
#include "netinfo.h"
#include "routes.h"
#include "ddp.h"

namespace At {

	class CablePort;

	class Nat : public Tdl::Poller {
	public:
		static const unsigned int SLOTS = AT_NAT_SLOTS;

		/* A machine on the cable. A free slot has a cable address of 0.0. */
		struct Slot {
			NodeAddr	cable_addr;	/* the cable's network, the node ID */
			NodeAddr	eth_addr;	/* 0.0 until the Resolver holds it */
			/* Its last ASP GetStatus, from socket status_sock (0 for none) */
			uint16_t	status_tid;
			uint8_t		status_sock;
		};

		/* What crossed, and what was dropped, for the console */
		struct Stats {
			uint32_t	to_eth, to_cable, turned;
			uint32_t	lookups_to_eth;		/* the cable's lookups */
			uint32_t	lookups_to_cable;	/* Ethernet's lookups */
			uint32_t	no_slot;	/* every slot in use */
			uint32_t	probing;	/* the Ethernet address not held yet */
			uint32_t	no_aarp;	/* the destination's hardware address */
			uint32_t	no_route;	/* nowhere to send it */
			uint32_t	hops;		/* at the most hops already */
		};

		Nat(Lt::Engine *engine, Aarp::Resolver *aarp, const NetInfo *info,
		    const Routes *routes, const CablePort *cable);

		/* Start, from no slots, with the box's Ethernet hardware address. stop()
		 * gives up the slots' Ethernet addresses.
		 */
		void		start(const uint8_t mac[6]);
		void		stop();

		inline bool	on() const		{ return m_on; }

		/* Turn the server info filter on or off. It is on from the start. When on,
		 * the NAT removes the IP addresses and the versions after AFP 2.1 from the
		 * server info that answers a Mac's ASP GetStatus (afp.h), so the Mac uses
		 * AFP 2.1 over AppleTalk at once. A Mac that can reach the server over IP
		 * needs it off, to use TCP.
		 */
		inline void	set_info_filter(bool on)	{ m_info_filter = on; }
		inline bool	info_filter() const		{ return m_info_filter; }
		inline const Stats *stats() const	{ return &m_stats; }
		inline const Slot *slot(unsigned int i) const	{ return &m_slots[i]; }

		/* A DDP packet arrived from node on the cable: make its slot if it has
		 * none, once the box is the cable's router
		 */
		void		seen(uint8_t node, uint64_t now);

		/* A datagram from node on the cable, with skb's data at its long header,
		 * which Ddp::check_long() passed. Return false if it isn't for another
		 * network: the caller keeps skb. Otherwise the NAT has sent skb, or dropped
		 * and freed it.
		 */
		bool		from_cable(Skb *skb, uint8_t node);

		/* A datagram from Ethernet, with skb's data at its long header, which
		 * Ddp::check_long() passed. Return false if it isn't for a slot: the
		 * caller keeps skb. Otherwise the NAT has sent skb, or dropped and freed it.
		 */
		bool		from_eth(Skb *skb);

		/* An NBP packet from node's socket sock on the cable to the box's NBP socket,
		 * with skb's data at the NBP header. Return false if it isn't a lookup
		 * request: the caller keeps skb. Otherwise the NAT has sent skb on
		 * Ethernet, or dropped and freed it.
		 */
		bool		lookup(Skb *skb, uint8_t node, uint8_t sock);

		/* Run at the current time */
		virtual void	poll();

		/* Follow the Resolver's addresses and the cable's number into the slots, at
		 * now in microseconds, and print the changes
		 */
		void		run(uint64_t now);

	private:
		Slot *		find_cable(uint8_t node);
		Slot *		find_eth(NodeAddr addr);
		void		to_cable(Skb *skb, uint8_t node);
		void		rewrite_tuples(uint8_t *p, const uint8_t *end);
		bool		eth_lookup(Skb *skb);
		bool		drop(Skb *skb, uint32_t *count);
		void		status_request(Slot *s, const Ddp::Long *h);
		void		status_answer(Slot *s, Ddp::Long *h);

		Lt::Engine *	m_engine;
		Aarp::Resolver *m_aarp;
		const NetInfo *	m_info;
		const Routes *	m_routes;
		const CablePort *m_cable;
		bool		m_on;
		bool		m_info_filter;
		uint8_t		m_mac[6];
		Slot		m_slots[SLOTS];
		Stats		m_stats;
	};

} /* namespace At */

#endif /* __AT_NAT_H */
