#ifndef __AT_CABLE_PORT_H
#define __AT_CABLE_PORT_H

/*
 * The box's AppleTalk port on the cable: the LocalTalk side of the NAT, where the box is
 * the cable's router. It is the LocalTalk Engine's client: it keeps ARMED Skbs of its
 * own armed for it, takes what the Engine receives for the box's node ID or the
 * broadcast, and sends through it.
 *
 * At start, the Engine claims the box's node ID, in the servers' range (128-254). The
 * cable's network number, the zone and the zone list come from the Wi-Fi side (Routes,
 * NetInfo, ZoneList). Until Routes knows the number, the box stays silent on the cable,
 * and a Mac there runs with network 0 and no router. Then the box:
 * - broadcasts RTMP Data every RTMP_EVERY_US, and at once when the number changes: the
 *   cable's number, the box's node ID, and the cable's tuple;
 * - answers an RTMP Request with an RTMP Response, the number and the node ID;
 * - answers ZIP's zone queries over ATP: GetMyZone and GetLocalZones with the cable's
 *   zone, GetZoneList with the Wi-Fi router's list. The cable's zone is the Wi-Fi
 *   network's, and the list holds it alone when the router gave none; without a
 *   router, the zone is DEFAULT_ZONE.
 *
 * RTMP Data from another node means another router on the cable: the box stops being
 * the router, and stays silent until it starts again.
 *
 * The NAT (nat.h), once set, hears of every DDP packet from a node on the cable, and
 * takes the datagrams for other networks, and the name lookups for the router.
 *
 * The caller polls it from one loop, the Wi-Fi side's.
 */

#include <cstdint>

#include "tdl_poll.h"

#include "net/skb.h"
#include "net/localtalk/engine.h"
#include "at.h"
#include "netinfo.h"
#include "routes.h"
#include "zones.h"

namespace At {

	class Nat;

	class CablePort : public Tdl::Poller {
	public:
		static const unsigned int SKBS = 8;
		static const unsigned int ARMED = 4;
		static const uint64_t RTMP_EVERY_US = 10000000;
		static const uint8_t NODE_LO = 128;
		static const uint8_t NODE_HI = 254;

		/* The zone without a router on Wi-Fi: a length byte, then the characters */
		static const uint8_t DEFAULT_ZONE[];

		/* What arrived and went, for the console */
		struct Stats {
			uint32_t	in, bad, rtmp_requests, zone_queries, other;
			uint32_t	rtmp_data;
		};

		CablePort(Lt::Engine *engine, const NetInfo *info, const Routes *routes,
			  const ZoneList *zones);

		/* Start: claim the box's node ID, and be the cable's router once the routes
		 * are known. stop() goes silent, and stops claiming.
		 */
		void		start();
		void		stop();

		/* Hand the NAT what is for it, from now on */
		inline void	set_nat(Nat *nat)	{ m_nat = nat; }

		inline bool	on() const		{ return m_on; }
		inline const Stats *stats() const	{ return &m_stats; }

		/* Return whether the box is the cable's router now, with a node ID and a
		 * network number, and no other router heard
		 */
		bool		routing() const;

		/* Return whether another router was heard on the cable */
		inline bool	other_router() const	{ return m_other; }

		/* The cable's zone, a length byte then the characters */
		const uint8_t *	zone() const;

		/* Run at the current time */
		virtual void	poll();

		/* Run at now, in microseconds: what poll() does */
		void		run(uint64_t now);

	private:
		bool		received(Skb *skb, uint64_t now);
		Skb *		alloc();
		void		send(Skb *skb, uint8_t dst_node, uint8_t dsock, uint8_t ssock,
				     uint8_t type);
		void		send_rtmp_data(uint64_t now);
		void		rtmp_request(uint8_t node, uint8_t sock, const uint8_t *p,
					     const uint8_t *end);
		void		zone_query(uint8_t node, uint8_t sock, const uint8_t *p,
					   const uint8_t *end);
		void		report(uint64_t now);

		Lt::Engine *	m_engine;
		const NetInfo *	m_info;
		const Routes *	m_routes;
		const ZoneList *m_zones;
		Nat *		m_nat;
		SkbPool		m_pool;
		bool		m_on;
		unsigned int	m_armed;
		bool		m_other;	/* another router on the cable */
		uint16_t	m_sent_net;	/* in the last RTMP Data */
		uint64_t	m_next_rtmp_us;
		Stats		m_stats;

		/* What report() last printed */
		bool		m_shown_routing;
		bool		m_shown_other;
	};

} /* namespace At */

#endif /* __AT_CABLE_PORT_H */
