#ifndef __AT_ROUTES_H
#define __AT_ROUTES_H

/*
 * The routes on Wi-Fi, and the cable's network number they leave free.
 *
 * The box is the cable's router, so the cable needs a network number of its own, which
 * no route on the internet holds. Routes keeps the ranges of every RTMP tuple it hears
 * on Wi-Fi, from any router, up to MAX of them, until a stop; it never ages them, since
 * a stale one only narrows the choice.
 *
 * When the Wi-Fi network is ready (NetInfo), ask() adds its range, and asks its router
 * for the whole table with an RTMP Route Data Request, which the router answers with
 * RTMP Data to the box, unicast. Once Data from that router came and the line stayed
 * quiet for QUIET_US, the routes are known. The 10 s RTMP Data broadcast counts too,
 * for a router that ignores the request: the box asks RDR_TRIES times, RDR_EVERY_US
 * apart, then takes what it has. Without a router, the routes are known at once.
 *
 * Then Routes picks the cable's number: at random, in 1-NET_TOP (below the startup
 * range), in no route and next to none (an administrator numbers a new network next to
 * the others). A tuple heard later that holds the number makes it pick another. The
 * number never changes otherwise: a router heard late makes it ask again, and keep the
 * number unless the answer holds it.
 *
 * The caller feeds it the DDP packets that arrive, and polls it, from one loop, passing
 * the time; it sends through EthDev, with Skbs from the pool it was given.
 */

#include <cstdint>

#include "net/skb.h"
#include "at.h"
#include "aarp.h"
#include "netinfo.h"

namespace At {

	class Routes {
	public:
		static const unsigned int MAX = 64;
		static const unsigned int RDR_TRIES = 6;
		static const uint64_t RDR_EVERY_US = 2000000;
		static const uint64_t QUIET_US = 500000;
		static const uint16_t NET_TOP = 0xfeff;

		enum State {
			State_Off,
			State_Asking,		/* the request sent, the table coming */
			State_Known,
		};

		/* A route's range, in the CPU's byte order */
		struct Range {
			uint16_t	start, end;
		};

		Routes(SkbPool *pool, Aarp::Resolver *aarp, NetInfo *info);

		/* Start with no routes, with the box's Ethernet address. stop() forgets the
		 * cable's number.
		 */
		void		start(const uint8_t mac[6]);
		void		stop();

		/* Take the routes in, from NetInfo's network and router: call it each time
		 * NetInfo becomes ready
		 */
		void		ask(uint64_t now);

		/* Handle a DDP packet from Wi-Fi: skb's data is its long header, which
		 * Ddp::check_long() passed. Return true if it was RTMP Data, whose tuples it
		 * reads; the caller frees skb.
		 */
		bool		input(Skb *skb, uint64_t now);

		/* Ask again, and decide when the routes are known */
		void		poll(uint64_t now);

		inline State	state() const		{ return m_state; }
		inline unsigned int count() const	{ return m_count; }
		inline const Range *route(unsigned int i) const { return &m_routes[i]; }

		/* Return the cable's network number, 0 until the routes are known */
		inline uint16_t	cable_net() const	{ return m_cable_net; }

	private:
		void		send_rdr();
		void		add(uint16_t start, uint16_t end);
		void		known();
		void		pick();

		SkbPool *	m_pool;
		Aarp::Resolver *m_aarp;
		NetInfo *	m_info;
		uint8_t		m_mac[6];
		State		m_state;
		Range		m_routes[MAX];
		unsigned int	m_count;
		uint16_t	m_cable_net;

		/* Asking */
		uint8_t		m_tries;
		uint64_t	m_next_us;
		bool		m_answered;
		uint64_t	m_heard_us;	/* the router's last Data */
	};

} /* namespace At */

#endif /* __AT_ROUTES_H */
