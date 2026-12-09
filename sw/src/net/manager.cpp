/*
 * What TalkBox does with the LocalTalk cable (manager.h)
 */
#include <cstdio>

#include "log_subsystems.h"
#include "manager.h"
#include "udp.h"
#include "wifi.h"
#include "appletalk/eth_dev.h"

using namespace Tdl;

namespace Net {

	static const uint32_t SETTING_MODE = kv_key("NETM");
	static const uint32_t SETTING_CABLE = kv_key("LTCB");

	Manager::Manager(KVStore *settings, Lt::Engine *engine, At::EthPort *eth,
			 At::CablePort *cable, At::Nat *nat)
		: m_settings(settings), m_engine(engine), m_bridge(engine),
		  m_eth(eth), m_cable_port(cable), m_nat(nat), m_eth_wifi_up(false),
		  m_mode(Mode_Off), m_cable(Lt::Engine::Cable_Auto), m_failed(false),
		  m_printed_sum(0)
	{
		uint8_t b;

		if (settings->valid() && settings->get(SETTING_MODE, &b, 1) == 1 &&
		    b < Mode_Count)
			m_mode = (Mode)b;
		if (settings->valid() && settings->get(SETTING_CABLE, &b, 1) == 1 &&
		    b <= Lt::Engine::Cable_Crossed)
			m_cable = (Lt::Engine::Cable)b;
		if (m_cable != Lt::Engine::Cable_Auto)
			engine->set_cable(m_cable);
	}

	void Manager::save(uint32_t key, uint8_t b)
	{
		if (m_settings->valid() && m_settings->set(key, &b, 1))
			tlog_alert(LogSub_Sys, "settings: the LocalTalk mode or cable couldn't be "
				   "kept");
	}

	void Manager::set_mode(Mode mode)
	{
		if (mode == m_mode || mode >= Mode_Count)
			return;
		m_mode = mode;
		m_failed = false;
		save(SETTING_MODE, mode);
	}

	const char *Manager::mode_name(Mode mode)
	{
		static const char *const NAMES[] = { "Off", "LToUDP", "EtherTalk" };

		return mode < Mode_Count ? NAMES[mode] : "";
	}

	void Manager::set_cable(Lt::Engine::Cable cable)
	{
		if (cable == m_cable)
			return;
		m_cable = cable;
		save(SETTING_CABLE, cable);
		m_engine->set_cable(cable);
	}

	const char *Manager::cable_name(Lt::Engine::Cable cable)
	{
		static const char *const NAMES[] = { "Auto", "Straight", "Crossed" };

		return cable <= Lt::Engine::Cable_Crossed ? NAMES[cable] : "";
	}

	/* Start the bridge when the mode and Wi-Fi allow, and stop it when they no longer do.
	 * A short Wi-Fi drop leaves it running: the socket outlives a rejoin.
	 */
	void Manager::run_bridge()
	{
		bool want = m_mode == Mode_LToUdp && Wifi::state() == Wifi::State_Up;

		if (want && !m_bridge.running() && !m_failed) {
			if (m_bridge.start()) {
				tlog_info(LogSub_Net, "LToUDP bridge on");
			} else {
				tlog_alert(LogSub_Net, "LToUDP bridge: no socket");
				m_failed = true;
			}
		} else if (m_bridge.running() && (m_mode != Mode_LToUdp ||
						  Wifi::state() == Wifi::State_Off)) {
			m_bridge.stop();
			tlog_info(LogSub_Net, "LToUDP bridge off");
		}
	}

	/* Start EtherTalk mode when the mode and Wi-Fi allow, and stop it when the
	 * mode changes or Wi-Fi is turned off. Through a Wi-Fi drop it keeps running, its
	 * Macs' NAT slots with it; once Wi-Fi is up again, let the AppleTalk broadcast
	 * through the chip's filter again, in case the rejoin cleared it.
	 */
	void Manager::run_ethertalk()
	{
		bool up = Wifi::state() == Wifi::State_Up;

		if (!m_eth->on()) {
			if (m_mode != Mode_EtherTalk || !up)
				return;
			m_eth->start(Wifi::mac());
			m_cable_port->start();
			m_nat->start(Wifi::mac());
			m_eth_wifi_up = true;
			tlog_info(LogSub_At, "EtherTalk on");
			return;
		}
		if (m_mode != Mode_EtherTalk || Wifi::state() == Wifi::State_Off) {
			stop_ethertalk();
			return;
		}
		if (up && !m_eth_wifi_up) {
			tlog_info(LogSub_At, "Wi-Fi back: letting the AppleTalk broadcast through again");
			m_eth->refilter();
		}
		m_eth_wifi_up = up;
	}

	/* Stop EtherTalk mode's three parts, and log what they counted */
	void Manager::stop_ethertalk()
	{
		const At::EthPort::Stats *p = m_eth->stats();
		const At::EthDev::Stats *d = At::EthDev::stats();
		const At::CablePort::Stats *c = m_cable_port->stats();
		const At::Nat::Stats *n = m_nat->stats();

		m_nat->stop();
		m_cable_port->stop();
		m_eth->stop();
		tlog_info(LogSub_At, "EtherTalk off");
		tlog_info(LogSub_At, "Wi-Fi side: %lu AARP, %lu DDP, %lu bad, %u addresses known; "
			  "device: %lu in (%lu no Skb, %lu too long), %lu out (%lu errors)",
			  (unsigned long)p->aarp, (unsigned long)p->ddp, (unsigned long)p->bad,
			  m_eth->aarp()->known(), (unsigned long)d->rx_frames,
			  (unsigned long)d->rx_no_skb, (unsigned long)d->rx_too_long,
			  (unsigned long)d->tx_frames, (unsigned long)d->tx_errors);
		tlog_info(LogSub_At, "cable side: %lu in (%lu bad, %lu RTMP requests, "
			  "%lu zone queries, %lu other), %lu RTMP Data out",
			  (unsigned long)c->in, (unsigned long)c->bad,
			  (unsigned long)c->rtmp_requests, (unsigned long)c->zone_queries,
			  (unsigned long)c->other, (unsigned long)c->rtmp_data);
		tlog_info(LogSub_Nat, "%lu to Ethernet, %lu to the cable, %lu turned back, "
			  "%lu lookups to Ethernet, %lu to the cable",
			  (unsigned long)n->to_eth, (unsigned long)n->to_cable,
			  (unsigned long)n->turned, (unsigned long)n->lookups_to_eth,
			  (unsigned long)n->lookups_to_cable);
		tlog_info(LogSub_Nat, "dropped: %lu no slot, %lu probing, %lu not in the "
			  "AARP cache, %lu no route, %lu hops", (unsigned long)n->no_slot,
			  (unsigned long)n->probing, (unsigned long)n->no_aarp,
			  (unsigned long)n->no_route, (unsigned long)n->hops);
	}

	/* Log the bridge's and its sockets' counters at the debug level, every 5 s while
	 * they change
	 */
	void Manager::print_counters()
	{
		if (!m_bridge.running() || !m_next_print.reached() ||
		    !Tdl::Log::shows(LogSub_Net, Tdl::Log::Level_Debug))
			return;
		m_next_print = TimeStamp::timeout_ms(5000);

		const UdpBridge::Stats *b = m_bridge.stats();
		const Udp::Stats *g = m_bridge.udp_stats();
		const Udp::Stats *u = m_bridge.unicast_stats();
		uint32_t sum = b->to_udp + b->to_cable + b->dropped + b->unicast_nodes + g->rx +
			       g->rx_no_skb + g->rx_too_long + u->rx + u->rx_no_skb +
			       u->rx_too_long + u->tx + u->tx_errors;

		if (sum == m_printed_sum)
			return;
		m_printed_sum = sum;
		tlog_debug(LogSub_Net, "bridge: %lu to UDP (%lu unicast), %lu to the cable, "
			   "%lu dropped, %lu ENQ ACKs, %lu UDP nodes, %lu unicast nodes",
			   (unsigned long)b->to_udp, (unsigned long)b->to_unicast,
			   (unsigned long)b->to_cable, (unsigned long)b->dropped,
			   (unsigned long)b->enq_acks, (unsigned long)b->nodes,
			   (unsigned long)b->unicast_nodes);
		tlog_debug(LogSub_Net, "bridge sockets: group: %lu in (%lu no Skb, %lu too long); "
			   "own port: %lu in (%lu no Skb, %lu too long), %lu out (%lu errors)",
			   (unsigned long)g->rx, (unsigned long)g->rx_no_skb,
			   (unsigned long)g->rx_too_long, (unsigned long)u->rx,
			   (unsigned long)u->rx_no_skb, (unsigned long)u->rx_too_long,
			   (unsigned long)u->tx, (unsigned long)u->tx_errors);
	}

	void Manager::poll()
	{
		Udp::poll_all();
		run_bridge();
		run_ethertalk();
		m_bridge.poll();
		print_counters();
	}

}
