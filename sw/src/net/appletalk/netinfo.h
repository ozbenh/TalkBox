#ifndef __AT_NETINFO_H
#define __AT_NETINFO_H

/*
 * The Wi-Fi network's information, as an EtherTalk node learns it at startup: its range,
 * its zone and the zone's multicast address, and the router.
 *
 * At start, the box takes its own address (the Resolver's Ethernet address BOX) in the
 * startup range (0xFF00-0xFFFE), then asks the routers with ZIP GetNetInfo, GNI_TRIES
 * times, GNI_EVERY_US apart. A reply gives the range and the zone: the box joins the
 * zone's multicast address, and takes a new address in the range if its own lies outside.
 * Without a reply, the box goes on in the startup range with no zone, unless it heard a
 * router's RTMP Data, whose range it then takes.
 *
 * RTMP Data from Wi-Fi, and the GetNetInfo Reply, give the router: its address and
 * Ethernet address, which off-net traffic goes to, and its network's range. A router
 * quiet for ROUTER_AGE_US is gone. A router heard while the box has none, or a range
 * other than the box's, makes it ask again.
 *
 * The caller feeds it the DDP packets that arrive, and polls it, from one loop, passing
 * the time; it sends through EthDev, with Skbs from the pool it was given.
 */

#include <cstdint>

#include "net/skb.h"
#include "at.h"
#include "ddp.h"
#include "aarp.h"

namespace At {

	class NetInfo {
	public:
		static const unsigned int GNI_TRIES = 5;
		static const uint64_t GNI_EVERY_US = 1000000;
		static const uint64_t ROUTER_AGE_US = 50000000;
		static const uint16_t STARTUP_LO = 0xff00;
		static const uint16_t STARTUP_HI = 0xfffe;

		enum State {
			State_Off,
			State_Probing,		/* taking the address in the startup range */
			State_Asking,		/* GetNetInfo sent, no reply yet */
			State_Moving,		/* taking an address in the new range */
			State_Ready,
		};

		NetInfo(SkbPool *pool, Aarp::Resolver *aarp);

		/* Start learning, with the box's Ethernet address. The Resolver has started. */
		void		start(const uint8_t mac[6], uint64_t now);

		/* Stop, and leave the zone's multicast address */
		void		stop();

		/* Handle a DDP packet from Wi-Fi, from the Ethernet address src: skb's data is
		 * its long header, which Ddp::check_long() passed. Return true if it was
		 * RTMP Data or a GetNetInfo Reply, which it reads; the caller frees skb.
		 */
		bool		input(const uint8_t src[6], Skb *skb, uint64_t now);

		/* Move on from the probes, ask again, give up, and age the router */
		void		poll(uint64_t now);

		inline State	state() const		{ return m_state; }
		inline uint16_t	lo() const		{ return m_lo; }
		inline uint16_t	hi() const		{ return m_hi; }

		/* The zone's name, a length byte then the characters: length 0 for none */
		inline const uint8_t *zone() const	{ return m_zone; }

		/* Return whether a router is there, and its address and Ethernet address */
		inline bool	router() const		{ return m_router; }
		inline NodeAddr	router_addr() const	{ return m_router_addr; }
		inline const uint8_t *router_mac() const { return m_router_mac; }

	private:
		void		ask(uint64_t now);
		void		send_gni();
		void		take_range(uint16_t lo, uint16_t hi, uint64_t now);
		void		rtmp(const uint8_t src[6], const uint8_t *p, const uint8_t *end,
				     uint64_t now);
		void		gni_reply(const uint8_t src[6], const Ddp::Long *h,
					  const uint8_t *p, const uint8_t *end, uint64_t now);

		SkbPool *	m_pool;
		Aarp::Resolver *m_aarp;
		uint8_t		m_mac[6];
		State		m_state;
		uint16_t	m_lo, m_hi;
		uint8_t		m_zone[1 + NAME_MAX];
		uint8_t		m_mcast[6];
		bool		m_mcast_joined;
		uint8_t		m_tries;
		uint64_t	m_next_us;

		bool		m_router;
		NodeAddr	m_router_addr;
		uint8_t		m_router_mac[6];
		uint16_t	m_router_lo, m_router_hi;
		uint64_t	m_router_heard_us;
	};

} /* namespace At */

#endif /* __AT_NETINFO_H */
