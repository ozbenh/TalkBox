/*
 * The box's AppleTalk port on Wi-Fi (eth_port.h)
 */
#include <cstdio>
#include <cstring>

#include "tdl_common.h"

#include "log_subsystems.h"

#include "elap.h"
#include "ddp.h"
#include "eth_dev.h"
#include "eth_port.h"
#include "nat.h"

using namespace Tdl;

namespace At {

	EthPort::EthPort()
		: m_pool(SKBS, 0), m_aarp(&m_pool), m_info(&m_pool, &m_aarp),
		  m_routes(&m_pool, &m_aarp, &m_info), m_zones(&m_pool, &m_aarp, &m_info),
		  m_nat(nullptr), m_on(false), m_joined(false), m_armed(0), m_ready(false), m_mac(), m_stats(),
		  m_shown_state(NetInfo::State_Off), m_shown_router(false), m_shown_addr(),
		  m_shown_cable_net(0), m_shown_zones(ZoneList::State_Off)
	{
	}

	void EthPort::start(const uint8_t mac[6])
	{
		uint64_t now = TimeStamp::now().get_us();

		memcpy(m_mac, mac, 6);
		m_stats = Stats();
		m_joined = EthDev::multicast(Elap::BROADCAST, true);
		EthDev::open(&m_q);
		m_aarp.start(mac);
		m_info.start(mac, now);
		m_routes.start(mac);
		m_zones.start(mac);
		m_on = true;
		m_ready = false;
		m_shown_state = NetInfo::State_Off;
		m_shown_router = false;
		m_shown_addr = NodeAddr();
		m_shown_cable_net = 0;
		m_shown_zones = ZoneList::State_Off;
		if (!m_joined)
			tlog_alert(LogSub_At, "the AppleTalk broadcast isn't let through");
	}

	void EthPort::stop()
	{
		EthDev::close();
		m_info.stop();
		m_routes.stop();
		m_zones.stop();
		if (m_joined)
			EthDev::multicast(Elap::BROADCAST, false);
		m_joined = false;
		m_on = false;
	}

	void EthPort::refilter()
	{
		if (!m_on)
			return;
		m_joined = EthDev::multicast(Elap::BROADCAST, true);
		if (!m_joined)
			tlog_alert(LogSub_At, "the AppleTalk broadcast isn't let through");
	}

	void EthPort::poll()
	{
		run(TimeStamp::now().get_us());
	}

	void EthPort::run(uint64_t now)
	{
		Skb *skb;

		/* What arrived before a stop still comes back here */
		while ((skb = m_q.received.pop())) {
			m_armed--;
			if (!m_on || !received(skb, now))
				skb->free();
		}
		if (!m_on)
			return;
		while (m_armed < ARMED && (skb = m_pool.alloc_rx())) {
			m_q.armed.push(skb);
			m_armed++;
		}
		m_aarp.poll(now);
		m_info.poll(now);

		bool ready = m_info.state() == NetInfo::State_Ready;

		if (ready && !m_ready) {
			m_routes.ask(now);
			m_zones.ask(now);
		}
		m_ready = ready;
		m_routes.poll(now);
		m_zones.poll(now);
		report(now);
	}

	/* Climb a frame's layers, from its Ethernet header. Return true if the NAT took
	 * skb.
	 */
	bool EthPort::received(Skb *skb, uint64_t now)
	{
		ElapProto proto = Elap::check(skb);
		const Elap::Header *eh = (const Elap::Header *)skb->data();

		if (proto == Elap_None || !memcmp(eh->src, m_mac, 6)) {
			m_stats.bad += proto == Elap_None;
			return false;
		}
		skb->pull(sizeof(Elap::Header));
		if (proto == Elap_Aarp) {
			const Aarp::Packet *p = Aarp::check(skb);

			if (!p) {
				m_stats.bad++;
				return false;
			}
			m_stats.aarp++;
			m_aarp.input(p, now);
			return false;
		}

		const Ddp::Long *h = Ddp::check_long(skb);

		if (!h) {
			m_stats.bad++;
			return false;
		}
		m_stats.ddp++;
		m_aarp.glean(h->src(), eh->src, now);
		if (m_nat && m_nat->from_eth(skb))
			return true;
		m_info.input(eh->src, skb, now);
		m_routes.input(skb, now);
		m_zones.input(skb, now);
		return false;
	}

	/* Print what NetInfo, Routes and ZoneList learnt, when it changes, with the time in
	 * ms
	 */
	void EthPort::report(uint64_t now)
	{
		NetInfo::State state = m_info.state();
		bool router = m_info.router();
		NodeAddr box_addr = m_aarp.eth_addr(Aarp::Resolver::BOX);

		if (m_routes.cable_net() != m_shown_cable_net) {
			tlog_info(LogSub_At, "%u routes, the cable's network %u", m_routes.count(),
				  m_routes.cable_net());
			m_shown_cable_net = m_routes.cable_net();
		}
		if (m_zones.state() != m_shown_zones) {
			if (m_zones.state() == ZoneList::State_Known) {
				const uint8_t *z = m_zones.names();
				const uint8_t *end = z + m_zones.bytes();
				char names[Tdl::Log::TEXT_MAX + 1];
				unsigned int n = 0;

				/* As many as fit in a line */
				names[0] = 0;
				for (; z < end && n < sizeof(names); z += 1 + z[0])
					n += snprintf(names + n, sizeof(names) - n, " '%.*s'", z[0],
						      (const char *)z + 1);
				tlog_info(LogSub_At, "%u zones:%s", m_zones.count(), names);
			}
			m_shown_zones = m_zones.state();
		}

		if (state == m_shown_state && router == m_shown_router &&
		    box_addr == m_shown_addr)
			return;
		/* The address the box held, given up for another machine's */
		if (state == m_shown_state && state == NetInfo::State_Ready &&
		    box_addr != m_shown_addr)
			tlog_info(LogSub_At, "%u.%u is someone else's, now %u.%u",
				  m_shown_addr.net(), m_shown_addr.node(), box_addr.net(),
				  box_addr.node());
		if (state != m_shown_state && state == NetInfo::State_Asking)
			tlog_info(LogSub_At, "%u.%u, asking the network", box_addr.net(),
				  box_addr.node());
		if (state != m_shown_state && state == NetInfo::State_Ready) {
			const uint8_t *z = m_info.zone();

			tlog_info(LogSub_At, "%u.%u, range %u-%u, zone '%.*s'", box_addr.net(),
				  box_addr.node(), m_info.lo(), m_info.hi(), z[0],
				  (const char *)z + 1);
		}
		if (router != m_shown_router) {
			if (router)
				tlog_info(LogSub_At, "router %u.%u", m_info.router_addr().net(),
					  m_info.router_addr().node());
			else
				tlog_info(LogSub_At, "no router");
		}
		m_shown_state = state;
		m_shown_router = router;
		m_shown_addr = box_addr;
	}

} /* namespace At */
