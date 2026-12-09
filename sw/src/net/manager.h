#ifndef __NET_MANAGER_H
#define __NET_MANAGER_H

/*
 * What TalkBox does with the LocalTalk cable: nothing (Off), the LToUDP bridge to Wi-Fi
 * (udp_bridge.h), or EtherTalk: the Macs on the cable on EtherTalk on Wi-Fi, through the
 * NAT (appletalk/nat.h), with the box's AppleTalk ports on either side
 * (appletalk/eth_port.h, cable_port.h). The mode and the cable setting live in the
 * settings, kv_key("NETM") and kv_key("LTCB"), a byte each.
 *
 * The Manager starts the mode's side once the mode says so and Wi-Fi is up, and stops
 * it when the mode changes or Wi-Fi is turned off: a Wi-Fi drop leaves it running, and
 * EtherTalk mode lets the AppleTalk broadcast through the chip's filter again once
 * Wi-Fi is back. Off, the Engine has no client: it answers no RTS and drops what
 * comes. The Manager's poll also runs the LToUDP bridge, and the UDP sockets' own work
 * (udp.h).
 */

#include "tdl_poll.h"
#include "tdl_kvstore.h"

#include "net/localtalk/engine.h"
#include "udp_bridge.h"
#include "net/appletalk/eth_port.h"
#include "net/appletalk/cable_port.h"
#include "net/appletalk/nat.h"

namespace Net {

	class Manager : public Tdl::Poller {
	public:
		enum Mode {
			Mode_Off,
			Mode_LToUdp,
			Mode_EtherTalk,
			Mode_Count,
		};

		/* Read the mode and the cable setting, and apply the cable setting to engine.
		 * eth, cable and nat are EtherTalk mode's parts, already tied together.
		 * Construct it after Wi-Fi.
		 */
		Manager(Tdl::KVStore *settings, Lt::Engine *engine, At::EthPort *eth,
			At::CablePort *cable, At::Nat *nat);

		inline Mode	mode() const			{ return m_mode; }
		/* Change the mode and keep it in the settings; poll() then starts or stops
		 * the bridge
		 */
		void		set_mode(Mode mode);
		static const char *mode_name(Mode mode);

		inline Lt::Engine::Cable cable() const		{ return m_cable; }
		void		set_cable(Lt::Engine::Cable cable);
		static const char *cable_name(Lt::Engine::Cable cable);

		/* For their counters: the LToUDP bridge, and EtherTalk mode's NAT and
		 * whether it runs
		 */
		inline const UdpBridge *bridge() const	{ return &m_bridge; }
		inline const At::Nat *nat() const	{ return m_nat; }
		inline bool	ethertalk_on() const	{ return m_eth->on(); }

		virtual void	poll();

	private:
		void		save(uint32_t key, uint8_t b);
		void		run_bridge();
		void		run_ethertalk();
		void		stop_ethertalk();
		void		print_counters();

		Tdl::KVStore *	m_settings;
		Lt::Engine *	m_engine;
		UdpBridge	m_bridge;
		At::EthPort *	m_eth;
		At::CablePort *	m_cable_port;
		At::Nat *	m_nat;
		bool		m_eth_wifi_up;	/* Wi-Fi up, as EtherTalk mode last saw */
		Mode		m_mode;
		Lt::Engine::Cable m_cable;
		bool		m_failed;	/* the bridge's socket wouldn't open */
		/* TEMPORARY: the counters on the console, every 5 s while they change */
		Tdl::TimeStamp	m_next_print;
		uint32_t	m_printed_sum;
	};
}

#endif /* __NET_MANAGER_H */
