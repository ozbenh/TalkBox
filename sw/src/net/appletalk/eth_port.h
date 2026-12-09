#ifndef __AT_ETH_PORT_H
#define __AT_ETH_PORT_H

/*
 * The box's AppleTalk port on Wi-Fi: the EtherTalk side of the NAT. It owns the Skbs
 * the Ethernet device (eth_dev.h) receives into, the Resolver (aarp.h), NetInfo
 * (netinfo.h), the routes (routes.h) and the zones (zones.h).
 *
 * Each poll keeps ARMED Skbs armed for the device, and takes what arrived: it checks the
 * link header, hands AARP packets to the Resolver, learns from each DDP packet's source
 * (Aarp::Resolver::glean()), hands a DDP packet for a NAT slot to the NAT (nat.h), once
 * set, and any other to NetInfo, Routes and ZoneList.
 * Then it polls them all, has Routes and ZoneList ask each time NetInfo becomes ready,
 * and prints what they learnt when it changes.
 */

#include <cstdint>

#include "tdl_poll.h"

#include "net/skb.h"
#include "aarp.h"
#include "netinfo.h"
#include "routes.h"
#include "zones.h"

namespace At {

	class Nat;

	class EthPort : public Tdl::Poller {
	public:
		static const unsigned int SKBS = 16;
		static const unsigned int ARMED = 8;

		/* What arrived, for the console */
		struct Stats {
			uint32_t	aarp, ddp, bad;
		};

		EthPort();

		/* Start, with the box's Ethernet address, on a Wi-Fi network that is up: let
		 * the AppleTalk broadcast through the chip's filter, and learn the network.
		 * stop() undoes it.
		 */
		void		start(const uint8_t mac[6]);
		void		stop();

		/* Let the AppleTalk broadcast through the chip's filter again, after Wi-Fi
		 * joined its network again: a no-op if the chip still has it. It blocks
		 * for about 50 ms.
		 */
		void		refilter();

		/* Hand the NAT what is for it, from now on */
		inline void	set_nat(Nat *nat)	{ m_nat = nat; }

		inline bool	on() const		{ return m_on; }
		inline const Stats *stats() const	{ return &m_stats; }
		inline Aarp::Resolver *aarp()		{ return &m_aarp; }
		inline NetInfo *info()			{ return &m_info; }
		inline Routes *routes()			{ return &m_routes; }
		inline ZoneList *zones()		{ return &m_zones; }

		/* Run at the current time */
		virtual void	poll();

		/* Run at now, in microseconds: what poll() does */
		void		run(uint64_t now);

	private:
		bool		received(Skb *skb, uint64_t now);
		void		report(uint64_t now);

		SkbPool		m_pool;
		SkbQueues	m_q;
		Aarp::Resolver	m_aarp;
		NetInfo		m_info;
		Routes		m_routes;
		ZoneList	m_zones;
		Nat *		m_nat;
		bool		m_on;
		bool		m_joined;
		unsigned int	m_armed;
		bool		m_ready;	/* NetInfo, at the last poll */
		uint8_t		m_mac[6];
		Stats		m_stats;

		/* What report() last printed */
		NetInfo::State	m_shown_state;
		bool		m_shown_router;
		NodeAddr	m_shown_addr;
		uint16_t	m_shown_cable_net;
		ZoneList::State	m_shown_zones;
	};

} /* namespace At */

#endif /* __AT_ETH_PORT_H */
