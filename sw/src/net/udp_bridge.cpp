/*
 * The LToUDP bridge (udp_bridge.h)
 */
#include <cstdio>
#include <cstring>

#include "tdl_core.h"
#include "tdl_timer.h"

#include "log_subsystems.h"

#include "net/localtalk/llap.h"
#include "udp_bridge.h"

using namespace Tdl;
using namespace Lt;

namespace Net {

	/* How often the bridge looks for UDP nodes gone silent, in us */
	static const uint64_t AGE_EVERY_US = 10000000;

	/* The ACKs and probes the bridge builds come from the Wi-Fi pool's reserve */
	static const unsigned int WIFI_RESERVE = 2;

	/* A probe's signature, after its length, and the probe's size without the sender ID */
	static const uint8_t PROBE_SIGNATURE[4] = { 'L', 'T', 'U', 0x01 };
	static const unsigned int PROBE_SIZE = 3 + UdpBridge::PROBE_LEN;

	static uint32_t now_ms()
	{
		return (uint32_t)(timer_now_us() / 1000);
	}

	static uint32_t now_s()
	{
		/* Never 0, which m_heard keeps for never */
		return (uint32_t)(timer_now_us() / 1000000) + 1;
	}

	UdpBridge::UdpBridge(Lt::Engine *engine)
		: m_engine(engine), m_running(false), m_cable_pool(CABLE_SKBS, 0),
		  m_wifi_pool(WIFI_SKBS, WIFI_RESERVE), m_cable_armed(0), m_wifi_armed(0),
		  m_ucast_armed(0), m_port(PORT), m_sender_id(0), m_heard(), m_cable(),
		  m_peers(), m_next_age(0), m_stats()
	{
	}

	bool UdpBridge::start(uint16_t port)
	{
		if (m_running)
			return true;
		if (!m_udp.open(port))
			return false;
		if (!m_ucast.open(0)) {
			m_udp.close();
			return false;
		}
		m_port = port;
		m_udp.join_group(GROUP);
		m_udp.receive(&m_udp_rx);
		m_ucast.receive(&m_ucast_rx);
		m_sender_id = rand32();
		m_cable_armed = 0;
		m_engine->deliver_control(true);
		m_next_age = timer_now_us() + AGE_EVERY_US;
		m_running = true;
		arm();
		return true;
	}

	void UdpBridge::stop()
	{
		if (!m_running)
			return;
		m_running = false;
		m_engine->deliver_control(false);
		m_udp.close();
		m_ucast.close();
		memset(m_peers, 0, sizeof(m_peers));
		m_stats.unicast_nodes = 0;
		for (unsigned int n = 0; n < 256; n++) {
			if (m_heard[n])
				m_engine->answer(n, false);
			m_heard[n] = 0;
		}
		memset(m_cable, 0, sizeof(m_cable));
		m_stats.nodes = 0;
	}

	/* Keep both armed queues topped up. The Skbs the bridge leaves in the Engine's
	 * queue when it stops come back later, through another client.
	 */
	void UdpBridge::arm()
	{
		Skb *skb;

		while (m_cable_armed < CABLE_ARMED && (skb = m_cable_pool.alloc_rx())) {
			m_engine->rx_queues()->armed.push(skb);
			m_cable_armed++;
		}
		while (m_wifi_armed < WIFI_ARMED && (skb = m_wifi_pool.alloc_rx())) {
			m_udp_rx.armed.push(skb);
			m_wifi_armed++;
		}
		while (m_ucast_armed < WIFI_ARMED && (skb = m_wifi_pool.alloc_rx())) {
			m_ucast_rx.armed.push(skb);
			m_ucast_armed++;
		}
	}

	/* Return true if the bridge sends directed data for p's node unicast */
	bool UdpBridge::is_unicast(const Peer *p, uint32_t now) const
	{
		return p->state == Peer_Unicast && now - p->received_ms < NODE_TIMEOUT_MS;
	}

	/* Count the nodes that accept unicast, for the stats */
	void UdpBridge::count_unicast()
	{
		uint32_t now = now_ms();

		m_stats.unicast_nodes = 0;
		for (const Peer &p : m_peers)
			if (is_unicast(&p, now))
				m_stats.unicast_nodes++;
	}

	/* A packet from the cable: data, or an ENQ or ACK of the Mac's. It goes out on UDP
	 * behind our sender ID, in the same Skb: directed data unicast to a node that accepts
	 * it, the rest to the group.
	 */
	void UdpBridge::from_cable(Skb *skb)
	{
		const uint8_t *d = skb->data();

		if (skb->len() < 3 || d[HDR_TYPE] == Llap_Rts || d[HDR_TYPE] == Llap_Cts ||
		    skb->headroom() < ID_LEN) {
			m_stats.dropped++;
			skb->free();
			return;
		}

		uint8_t src = d[HDR_SRC];

		if (!(d[HDR_TYPE] & LLAP_CONTROL) && src && src != NODE_BROADCAST)
			m_cable[src >> 5] |= 1u << (src & 31);
		uint8_t dst = d[HDR_DST];
		const Peer *p = &m_peers[dst];
		bool unicast = !(d[HDR_TYPE] & LLAP_CONTROL) && dst != NODE_BROADCAST &&
			       is_unicast(p, now_ms());

		memcpy(skb->push(ID_LEN), &m_sender_id, ID_LEN);
		m_stats.to_udp++;
		if (unicast) {
			m_stats.to_unicast++;
			m_ucast.send_to(p->ip, p->port, skb);
		} else {
			m_ucast.send_to(GROUP, m_port, skb);
		}
	}

	/* Send a probe (src 0) or a probe's answer (dst 0) to ip and port, unicast */
	void UdpBridge::send_probe(uint32_t ip, uint16_t port, uint8_t dst, uint8_t src)
	{
		Skb *skb = m_wifi_pool.alloc();

		if (!skb)
			return;
		skb->reset(0);

		uint8_t *d = skb->put(ID_LEN + PROBE_SIZE);

		memcpy(d, &m_sender_id, ID_LEN);
		d += ID_LEN;
		d[HDR_DST] = dst;
		d[HDR_SRC] = src;
		d[HDR_TYPE] = PROBE_TYPE;
		d[3] = PROBE_LEN >> 8;
		d[4] = PROBE_LEN & 0xff;
		memcpy(d + 5, PROBE_SIGNATURE, sizeof(PROBE_SIGNATURE));
		d[9] = CAP_UNICAST;
		m_ucast.send_to(ip, port, skb);
	}

	/* Handle a probe or a probe's answer, after from_udp() pulls the sender ID. Answer
	 * a probe at once, for any node. An answer marks its node unicast if it comes from the address and port
	 * the bridge probed.
	 */
	void UdpBridge::handle_probe(const Skb *skb, uint32_t now)
	{
		const uint8_t *d = skb->data();

		if (skb->len() < PROBE_SIZE || memcmp(d + 5, PROBE_SIGNATURE, sizeof(PROBE_SIGNATURE)))
			return;

		uint8_t dst = d[HDR_DST], src = d[HDR_SRC];

		if (!src && dst && dst != NODE_BROADCAST) {
			send_probe(skb->src_ip, skb->src_port, 0, dst);
			return;
		}
		if (dst || !src || src == NODE_BROADCAST || !(d[9] & CAP_UNICAST))
			return;

		Peer *p = &m_peers[src];

		if (p->state == Peer_None || p->ip != skb->src_ip || p->port != skb->src_port)
			return;
		heard_unicast(skb, src, now);
	}

	/* Mark node unicast, at the address and port skb came from: it sent us unicast, or
	 * answered our probe
	 */
	void UdpBridge::heard_unicast(const Skb *skb, uint8_t node, uint32_t now)
	{
		Peer *p = &m_peers[node];
		bool was = is_unicast(p, now) && p->ip == skb->src_ip && p->port == skb->src_port;

		p->ip = skb->src_ip;
		p->port = skb->src_port;
		p->state = Peer_Unicast;
		p->received_ms = now;
		if (was)
			return;
		count_unicast();
		tlog_info(LogSub_Net, "bridge: node %u at %lu.%lu.%lu.%lu port %u accepts unicast",
			  node,
			  (unsigned long)(p->ip & 0xff), (unsigned long)(p->ip >> 8 & 0xff),
			  (unsigned long)(p->ip >> 16 & 0xff), (unsigned long)(p->ip >> 24),
			  p->port);
	}

	/* Probe node, which sent skb to the group from another port than PORT, unless it
	 * accepts unicast already or the last probe is recent. A node at another address or
	 * port, or one silent on unicast for NODE_TIMEOUT_MS, starts again.
	 */
	void UdpBridge::heard_multicast(const Skb *skb, uint8_t node, uint32_t now)
	{
		Peer *p = &m_peers[node];

		if (p->state == Peer_None || p->ip != skb->src_ip || p->port != skb->src_port ||
		    (p->state == Peer_Unicast && !is_unicast(p, now))) {
			bool recount = p->state == Peer_Unicast;

			p->ip = skb->src_ip;
			p->port = skb->src_port;
			p->state = Peer_Tentative;
			if (recount)
				count_unicast();
		} else if (p->state == Peer_Unicast || now - p->probed_ms < PROBE_TIMEOUT_MS) {
			return;
		}
		p->probed_ms = now;
		send_probe(p->ip, p->port, node, 0);
	}

	/* A UDP node that sent data or an ACK: the Engine answers for it from now on */
	void UdpBridge::heard(uint8_t node)
	{
		if (!node || node == NODE_BROADCAST)
			return;
		if (!m_heard[node]) {
			m_engine->answer(node, true);
			m_stats.nodes++;
		}
		m_heard[node] = now_s();
	}

	/* A UDP node asks whether a cable node has the ID node: say it does */
	void UdpBridge::ack_for_cable(uint8_t node)
	{
		Skb *skb = m_wifi_pool.alloc();

		if (!skb)
			return;
		skb->reset(0);

		uint8_t *d = skb->put(ID_LEN + 3);

		memcpy(d, &m_sender_id, ID_LEN);
		d[ID_LEN + HDR_DST] = node;
		d[ID_LEN + HDR_SRC] = node;
		d[ID_LEN + HDR_TYPE] = Llap_Ack;
		m_stats.enq_acks++;
		m_ucast.send_to(GROUP, m_port, skb);
	}

	/* A datagram from UDP; unicast if it came to the second socket. Unicast from a node
	 * marks it unicast. A node that sends from PORT is behind an old implementation now:
	 * forget it.
	 */
	void UdpBridge::from_udp(Skb *skb, bool unicast)
	{
		uint32_t id;

		if (skb->len() < ID_LEN + 3) {
			m_stats.dropped++;
			skb->free();
			return;
		}
		memcpy(&id, skb->data(), ID_LEN);
		/* Our own, looped back */
		if (id == m_sender_id) {
			skb->free();
			return;
		}
		skb->pull(ID_LEN);

		const uint8_t *d = skb->data();
		uint8_t dst = d[HDR_DST], src = d[HDR_SRC], type = d[HDR_TYPE];
		uint32_t now = now_ms();

		if (type == PROBE_TYPE) {
			handle_probe(skb, now);
			skb->free();
			return;
		}
		if (src && src != NODE_BROADCAST) {
			if (skb->src_port == m_port) {
				if (m_peers[src].state != Peer_None) {
					m_peers[src].state = Peer_None;
					count_unicast();
				}
			} else if (unicast) {
				heard_unicast(skb, src, now);
			} else if (type != Llap_Enq) {
				heard_multicast(skb, src, now);
			}
		}

		switch (type) {
		case Llap_Enq:
			/* A candidate, not an owner: it never joins the answer set */
			if (on_cable(dst))
				ack_for_cable(dst);
			break;
		case Llap_Ack:
			heard(src);
			break;
		default:
			if (type & LLAP_CONTROL) {
				m_stats.dropped++;
				break;
			}
			heard(src);
			if (dst == NODE_BROADCAST || on_cable(dst)) {
				m_stats.to_cable++;
				m_engine->send(skb);
				return;
			}
			m_stats.dropped++;
			break;
		}
		skb->free();
	}

	/* UDP nodes silent for AGE_S leave the answer set. Count the unicast nodes again too:
	 * a node stops being unicast when NODE_TIMEOUT_MS passes, and nothing counts it then.
	 */
	void UdpBridge::age()
	{
		uint64_t now = timer_now_us();

		if (now < m_next_age)
			return;
		m_next_age = now + AGE_EVERY_US;

		uint32_t s = now_s();

		for (unsigned int n = 0; n < 256; n++) {
			if (!m_heard[n] || s - m_heard[n] < AGE_S)
				continue;
			m_heard[n] = 0;
			m_engine->answer(n, false);
			m_stats.nodes--;
		}
		count_unicast();
	}

	void UdpBridge::poll()
	{
		Skb *skb;

		if (!m_running)
			return;
		while ((skb = m_engine->rx_queues()->received.pop())) {
			if (skb->pool() == &m_cable_pool && m_cable_armed)
				m_cable_armed--;
			from_cable(skb);
		}
		while ((skb = m_udp_rx.received.pop())) {
			m_wifi_armed--;
			from_udp(skb, false);
		}
		while ((skb = m_ucast_rx.received.pop())) {
			m_ucast_armed--;
			from_udp(skb, true);
		}
		arm();
		age();
	}

}
