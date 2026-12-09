#ifndef __NET_UDP_BRIDGE_H
#define __NET_UDP_BRIDGE_H

/*
 * The LToUDP bridge: the cable's LLAP packets to and from LToUDP, UDP
 * multicast to 239.192.76.84 port 1954, where each datagram holds a
 * 4-byte sender ID, then the LLAP packet. Snow and Mini vMac speak it.
 *
 * The bridge is the Engine's client: Net::Manager starts it and calls
 * its poll() from the poll loop. It does what Snow does on its side:
 * - Data, ENQ and ACK cross; RTS and CTS never do. The Engine answers
 *   the Mac's RTSs for the nodes the bridge hears over UDP, and ACKs
 *   the Mac's ENQs for them.
 * - A UDP node joins the answer set when the bridge hears data or an ACK
 *   from it, and leaves it after AGE_S of silence.
 * - An ENQ from UDP for a node ID that the bridge has heard on the cable
 *   gets an ACK over UDP, on the cable node's behalf.
 * - A data packet from UDP goes on the cable if its destination is the
 *   broadcast address or a node the bridge has heard on the cable.
 *
 * The Engine claims no node ID of its own in this mode.
 *
 * Wi-Fi access points hold multicast for the next beacon and never resend it, so
 * directed data goes unicast to the nodes that accept it (LToUDP-U). The bridge sends
 * everything from a second socket, on a port of its own, and keeps receiving the group on
 * PORT. It keeps an entry for each UDP node that sends from another port than PORT:
 * - When such a node sends to the group, the bridge sends a probe to the address and port
 *   it came from: an LLAP packet to the node, from node 0, of type PROBE_TYPE, which no
 *   LocalTalk driver accepts. It probes again after PROBE_TIMEOUT_MS without an answer.
 * - A peer answers a probe at once with the same packet from the node, to node 0. The
 *   bridge answers the probes it gets the same way, without checking that the node is
 *   on the cable.
 * - The node accepts unicast once the answer comes from where the probe went, or once
 *   the node sends us unicast. The bridge then sends directed data for it unicast, until
 *   NODE_TIMEOUT_MS passes without unicast from the node.
 * - A node that sends from another address or port starts again, and one that sends from
 *   PORT is behind an old implementation: the bridge forgets it.
 */

#include <cstdint>

#include "tdl_common.h"

#include "skb.h"
#include "udp.h"
#include "net/localtalk/engine.h"

namespace Net {

	class UdpBridge {
	public:
		static const uint32_t GROUP = 0x544cc0ef;	/* 239.192.76.84, network order */
		static const uint16_t PORT = 1954;
		/* How long a UDP node stays in the answer set after the bridge last hears it,
		 * in s
		 */
		static const uint32_t AGE_S = 600;
		/* The probe: an LLAP header of type PROBE_TYPE, a 16-bit length in network
		 * order (PROBE_LEN, the bytes after the header: LocalTalk drivers read it as
		 * a DDP length), the 4-byte signature "LTU" and its version, and a byte of
		 * capabilities
		 */
		static const uint8_t PROBE_TYPE = 0x00;
		static const uint16_t PROBE_LEN = 7;
		static const uint8_t CAP_UNICAST = 1u << 0;
		/* How long the bridge waits for a probe's answer before the next probe */
		static const uint32_t PROBE_TIMEOUT_MS = 5000;
		/* How long a node stays unicast after its last unicast packet */
		static const uint32_t NODE_TIMEOUT_MS = 10000;

		struct Stats {
			uint32_t	to_udp, to_cable;	/* packets */
			uint32_t	enq_acks;	/* our ACKs over UDP, for the cable */
			uint32_t	dropped;	/* RTS, CTS, short, not for the cable */
			uint32_t	nodes;		/* UDP nodes in the answer set */
			uint32_t	unicast_nodes;	/* nodes that accept unicast */
			uint32_t	to_unicast;	/* packets sent unicast */
		};

		UdpBridge(Lt::Engine *engine);

		/* Open the socket, join the group and take over the Engine's queues. Return
		 * false if the socket won't open. The tests pass another port.
		 */
		bool		start(uint16_t port = PORT);

		/* Give the Engine's queues back, and close the socket */
		void		stop();

		inline bool	running() const		{ return m_running; }
		inline const Stats *stats() const	{ return &m_stats; }
		inline const Net::Udp::Stats *udp_stats() const	{ return m_udp.stats(); }
		inline const Net::Udp::Stats *unicast_stats() const	{ return m_ucast.stats(); }

		/* Move the packets both ways, from the poll loop, while running */
		void		poll();

	private:
		/* The Skbs for each side, and how many each keeps armed. ATP answers a request
		 * with up to 8 packets of 578 bytes, which come from Wi-Fi in a few ms, while a
		 * pass of the loop can take 25 ms or more: each Wi-Fi socket keeps three such
		 * bursts armed, and the pool has room for the packets that wait for the cable.
		 */
		static const unsigned int CABLE_SKBS = 16;
		static const unsigned int CABLE_ARMED = 8;
		static const unsigned int WIFI_SKBS = 64;
		static const unsigned int WIFI_ARMED = 24;
		static const unsigned int ID_LEN = 4;

		enum PeerState : uint8_t {
			Peer_None,		/* a free entry */
			Peer_Tentative,		/* the bridge waits for its probe's answer */
			Peer_Unicast,		/* accepts unicast */
		};

		/* A UDP node that sends from another port than PORT */
		struct Peer {
			uint32_t	ip;		/* network order */
			uint16_t	port;
			PeerState	state;
			uint32_t	received_ms;	/* its last unicast packet or answer */
			uint32_t	probed_ms;	/* our last probe to it */
		};

		void		arm();
		void		from_cable(Skb *skb);
		void		from_udp(Skb *skb, bool unicast);
		bool		is_unicast(const Peer *p, uint32_t now) const;
		void		count_unicast();
		void		send_probe(uint32_t ip, uint16_t port, uint8_t dst, uint8_t src);
		void		handle_probe(const Skb *skb, uint32_t now);
		void		heard_unicast(const Skb *skb, uint8_t node, uint32_t now);
		void		heard_multicast(const Skb *skb, uint8_t node, uint32_t now);
		void		ack_for_cable(uint8_t node);
		void		heard(uint8_t node);
		void		age();
		inline bool	on_cable(uint8_t node) const
		{
			return m_cable[node >> 5] & 1u << (node & 31);
		}

		Lt::Engine *	m_engine;
		bool		m_running;
		SkbPool		m_cable_pool;
		SkbPool		m_wifi_pool;
		unsigned int	m_cable_armed;
		unsigned int	m_wifi_armed;
		unsigned int	m_ucast_armed;
		SkbQueues	m_udp_rx;
		SkbQueues	m_ucast_rx;
		Net::Udp	m_udp;		/* the group, on PORT */
		Net::Udp	m_ucast;	/* everything out, and unicast in */
		uint16_t	m_port;
		uint32_t	m_sender_id;	/* network order, random at start */
		/* When the bridge last heard each UDP node, in s; 0 for never */
		uint32_t	m_heard[256];
		uint32_t	m_cable[8];	/* the node IDs the bridge heard on the cable */
		Peer		m_peers[256];	/* by LLAP node */
		uint64_t	m_next_age;
		Stats		m_stats;
	};

}

#endif /* __NET_UDP_BRIDGE_H */
