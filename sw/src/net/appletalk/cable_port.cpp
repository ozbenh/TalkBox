/*
 * The box's AppleTalk port on the cable (cable_port.h)
 */
#include <cstdio>
#include <cstring>

#include "tdl_common.h"

#include "log_subsystems.h"

#include "net/localtalk/llap.h"
#include "ddp.h"
#include "rtmp.h"
#include "atp.h"
#include "zip.h"
#include "cable_port.h"
#include "nat.h"

using namespace Tdl;

namespace At {

	/* The Skbs the port builds into come from its pool's reserve */
	static const unsigned int RESERVE = 2;

	const uint8_t CablePort::DEFAULT_ZONE[] = "\x07TalkBox";

	CablePort::CablePort(Lt::Engine *engine, const NetInfo *info, const Routes *routes,
			     const ZoneList *zones)
		: m_engine(engine), m_info(info), m_routes(routes), m_zones(zones),
		  m_nat(nullptr), m_pool(SKBS, RESERVE), m_on(false), m_armed(0), m_other(false),
		  m_sent_net(0), m_next_rtmp_us(0), m_stats(), m_shown_routing(false),
		  m_shown_other(false)
	{
	}

	void CablePort::start()
	{
		m_stats = Stats();
		m_other = false;
		m_sent_net = 0;
		m_shown_routing = false;
		m_shown_other = false;
		/* The node ID the Engine still has from before, if any, first */
		uint8_t hint = m_engine->node();

		if (hint < NODE_LO || hint > NODE_HI)
			hint = NODE_LO + rand32() % (NODE_HI - NODE_LO + 1);
		m_engine->claim(NODE_LO, NODE_HI, hint);
		/* What it armed before its last stop went to the Engine's next client */
		m_armed = 0;
		m_on = true;
	}

	/* The Skbs left armed in the Engine come back later, through its next client */
	void CablePort::stop()
	{
		m_engine->claim(0, 0, 0);
		m_on = false;
	}

	bool CablePort::routing() const
	{
		return m_on && !m_other && m_engine->node() && m_routes->cable_net();
	}

	const uint8_t *CablePort::zone() const
	{
		return m_info->zone()[0] ? m_info->zone() : DEFAULT_ZONE;
	}

	void CablePort::poll()
	{
		run(TimeStamp::now().get_us());
	}

	void CablePort::run(uint64_t now)
	{
		Skb *skb;

		/* Stopped, the Engine's queues are its next client's: the 't' test's or the
		 * LToUDP bridge's
		 */
		if (!m_on)
			return;
		while ((skb = m_engine->rx_queues()->received.pop())) {
			if (skb->pool() == &m_pool && m_armed)
				m_armed--;
			if (!received(skb, now))
				skb->free();
		}
		while (m_armed < ARMED && (skb = m_pool.alloc_rx())) {
			m_engine->rx_queues()->armed.push(skb);
			m_armed++;
		}

		/* RTMP Data when it is due, at once for a new number, and at once again
		 * after a pause
		 */
		if (!routing())
			m_sent_net = 0;
		else if (m_routes->cable_net() != m_sent_net || now >= m_next_rtmp_us)
			send_rtmp_data(now);
		report(now);
	}

	/* Climb a packet's layers, from its LLAP header, and answer what is for the
	 * router: only once the box is it. Return true if the NAT took skb.
	 */
	bool CablePort::received(Skb *skb, uint64_t now)
	{
		const uint8_t *llap = skb->data();
		uint8_t src, dsock, ssock, type;

		if (skb->len() < 3) {
			m_stats.bad++;
			return false;
		}
		src = llap[Lt::HDR_SRC];
		skb->pull(3);
		if (llap[Lt::HDR_TYPE] == Lt::Llap_DdpShort) {
			const Ddp::Short *h = Ddp::check_short(skb);

			if (!h) {
				m_stats.bad++;
				return false;
			}
			m_stats.in++;
			if (m_nat)
				m_nat->seen(src, now);
			dsock = h->dsock;
			ssock = h->ssock;
			type = h->type;
			skb->pull(sizeof(Ddp::Short));
		} else if (llap[Lt::HDR_TYPE] == Lt::Llap_DdpLong) {
			const Ddp::Long *h = Ddp::check_long(skb);

			if (!h) {
				m_stats.bad++;
				return false;
			}
			m_stats.in++;
			if (m_nat) {
				m_nat->seen(src, now);
				if (m_nat->from_cable(skb, src))
					return true;
			}
			/* For a node beyond the box, which the NAT didn't take */
			if ((h->dnet && h->dnet != m_routes->cable_net()) ||
			    (h->dnode != m_engine->node() && h->dnode != NODE_BROADCAST)) {
				m_stats.other++;
				return false;
			}
			dsock = h->dsock;
			ssock = h->ssock;
			type = h->type;
			skb->pull(sizeof(Ddp::Long));
		} else {
			return false;
		}

		const uint8_t *p = skb->data();
		const uint8_t *end = p + skb->len();

		if (type == Ddp_Rtmp && dsock == Socket_Rtmp)
			m_other = true;
		else if (type == Ddp_RtmpRequest && dsock == Socket_Rtmp)
			rtmp_request(src, ssock, p, end);
		else if (type == Ddp_Atp && dsock == Socket_Zip)
			zone_query(src, ssock, p, end);
		else if (type == Ddp_Nbp && dsock == Socket_Nbp && m_nat &&
			 m_nat->lookup(skb, src, ssock))
			return true;
		else
			m_stats.other++;
		return false;
	}

	Skb *CablePort::alloc()
	{
		Skb *skb = m_pool.alloc();

		if (skb)
			skb->reset(HEADROOM);
		return skb;
	}

	/* Send skb's data in a datagram of type to a node on the cable, from the box's
	 * node: a short header, and LLAP's
	 */
	void CablePort::send(Skb *skb, uint8_t dst_node, uint8_t dsock, uint8_t ssock,
			     uint8_t type)
	{
		Ddp::push_short(skb, dsock, ssock, type);

		uint8_t *llap = skb->push(3);

		llap[Lt::HDR_DST] = dst_node;
		llap[Lt::HDR_SRC] = m_engine->node();
		llap[Lt::HDR_TYPE] = Lt::Llap_DdpShort;
		m_engine->send(skb);
	}

	/* Broadcast RTMP Data: the cable's number and the box's node ID, the marker of a
	 * nonextended network, then the cable's own tuple
	 */
	void CablePort::send_rtmp_data(uint64_t now)
	{
		Skb *skb = alloc();
		uint16_t net = m_routes->cable_net();

		if (!skb)
			return;

		Rtmp::Header *h = (Rtmp::Header *)skb->put(sizeof(Rtmp::Header));
		Rtmp::Tuple *t = (Rtmp::Tuple *)skb->put(2 * sizeof(Rtmp::Tuple));

		h->net = net;
		h->id_len = 8;
		h->id = m_engine->node();
		t[0].net = 0;
		t[0].distance = Rtmp::VERSION;
		t[1].net = net;
		t[1].distance = 0;
		send(skb, NODE_BROADCAST, Socket_Rtmp, Socket_Rtmp, Ddp_Rtmp);
		if (m_sent_net && net != m_sent_net)
			tlog_info(LogSub_At, "cable: network %u is in a route, now %u", m_sent_net,
				  net);
		m_stats.rtmp_data++;
		m_sent_net = net;
		m_next_rtmp_us = now + RTMP_EVERY_US;
	}

	/* An RTMP Request from node's socket sock: the Response, the cable's number and the
	 * box's node ID
	 */
	void CablePort::rtmp_request(uint8_t node, uint8_t sock, const uint8_t *p,
				     const uint8_t *end)
	{
		if (!routing() || p >= end || p[0] != Rtmp_Request)
			return;
		m_stats.rtmp_requests++;

		Skb *skb = alloc();

		if (!skb)
			return;

		Rtmp::Header *h = (Rtmp::Header *)skb->put(sizeof(Rtmp::Header));

		h->net = m_routes->cable_net();
		h->id_len = 8;
		h->id = m_engine->node();
		send(skb, node, sock, Socket_Rtmp, Ddp_Rtmp);
	}

	/* A zone query over ATP, from node's socket sock: the zones from the index asked,
	 * as many as fit in one response
	 */
	void CablePort::zone_query(uint8_t node, uint8_t sock, const uint8_t *p,
				   const uint8_t *end)
	{
		const Atp::Header *a = (const Atp::Header *)p;

		if (!routing() || end - p < (long)sizeof(Atp::Header) ||
		    (a->ctl & Atp::FUNCTION_MASK) != Atp::TREQ)
			return;

		const Zip::AtpUser *q = (const Zip::AtpUser *)a->user;
		const uint8_t *list = zone();
		const uint8_t *list_end = list + 1 + list[0];

		if (q->function != Zip_GetMyZone && q->function != Zip_GetLocalZones &&
		    q->function != Zip_GetZoneList)
			return;
		if (q->function == Zip_GetZoneList && m_zones->count()) {
			list = m_zones->names();
			list_end = list + m_zones->bytes();
		}
		m_stats.zone_queries++;

		Skb *skb = alloc();

		if (!skb)
			return;

		/* Skip to the index, from 1; GetMyZone has none */
		unsigned int skip = q->function == Zip_GetMyZone || !q->index ? 0 : q->index - 1;
		unsigned int n = 0;

		while (skip-- && list < list_end)
			list += 1 + list[0];
		while (list < list_end && skb->len() + 1 + list[0] <= Atp::DATA_MAX) {
			memcpy(skb->put(1 + list[0]), list, 1 + list[0]);
			list += 1 + list[0];
			n++;
		}

		Zip::AtpUser u;

		u.function = q->function != Zip_GetMyZone && list >= list_end;
		u.zero = 0;
		u.index = n;
		Atp::push(skb, Atp::TRESP | Atp::EOM, 0, a->tid, (const uint8_t *)&u);
		send(skb, node, sock, Socket_Zip, Ddp_Atp);
	}

	/* Print when the box becomes the cable's router or stops, with the time in ms */
	void CablePort::report(uint64_t now)
	{
		bool routing = this->routing();

		if (m_other && !m_shown_other)
			tlog_info(LogSub_At, "cable: another router there, the box stays silent");
		else if (routing && !m_shown_routing)
			tlog_info(LogSub_At, "cable: the router, %u.%u, zone '%.*s'",
				  m_routes->cable_net(), m_engine->node(), zone()[0],
				  (const char *)zone() + 1);
		else if (!routing && m_shown_routing && !m_other)
			tlog_info(LogSub_At, "cable: no longer the router");
		m_shown_routing = routing;
		m_shown_other = m_other;
	}

} /* namespace At */
