#ifndef __NET_UDP_H
#define __NET_UDP_H

/*
 * A UDP socket on Wi-Fi, for LToUDP. Datagrams cross the boundary in Skbs (skb.h), as
 * EtherTalk frames do (net/appletalk/eth_dev.h): receive() makes the socket fill Skbs
 * from q->armed with each datagram's payload, with its source in src_ip and src_port
 * (network order and host order), and push them on q->received.
 *
 * One implementation per build: udp_pico.cpp on lwIP (the receive side runs in the
 * CYW43's async context), sim/net_udp_sim.cpp on the host's sockets.
 */

#include <cstdint>

#include "skb.h"

namespace Net {

	class Udp {
	public:
		struct Stats {
			uint32_t	rx, rx_no_skb, rx_too_long;
			uint32_t	tx, tx_errors;
		};

		Udp();
		~Udp();

		bool		open(uint16_t port);
		/* group: IPv4, network order */
		bool		join_group(uint32_t group);
		void		receive(SkbQueues *q);
		/* Send skb's data to ip (network order) and port, from the poll loop. The
		 * socket copies it, then frees the skb with its status.
		 */
		void		send_to(uint32_t ip, uint16_t port, Skb *skb);
		void		close();

		inline const Stats *stats() const	{ return &m_stats; }

		/* Do the implementation's own work for every open socket, from the poll loop
		 * (Net::Manager calls it): the simulator reads its sockets here, the Pico has
		 * nothing to do.
		 */
		static void	poll_all();

		/* For the implementation */
		void *		m_impl;
		SkbQueues *	m_queues;
		Stats		m_stats;
	};
}

#endif /* __NET_UDP_H */
