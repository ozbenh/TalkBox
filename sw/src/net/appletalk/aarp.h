#ifndef __AT_AARP_H
#define __AT_AARP_H

/*
 * AARP, which maps AppleTalk addresses to Ethernet addresses on EtherTalk. Its packet is
 * the whole frame after the SNAP header: a request asks who holds an address, a
 * response answers, and a probe asks whether anyone holds an address its sender wants
 * to take. The Resolver below is the box's side of it.
 */

#include <cstdint>

#include "tdl_endian.h"

#include "tdl_simple_hash_table.h"

#include "net/skb.h"
#include "at.h"

namespace At {

	enum AarpFunction {
		Aarp_Request	= 1,
		Aarp_Response	= 2,
		Aarp_Probe	= 3,
	};

	namespace Aarp {

		/* An AppleTalk address as AARP holds it: a zero byte, the network, the node */
		struct Addr {
			uint8_t		zero;
			Tdl::be16	net;
			uint8_t		node;

			inline NodeAddr	addr() const	{ return NodeAddr(net, node); }

			inline void set(NodeAddr a)
			{
				zero = 0;
				net = a.net();
				node = a.node();
			}
		};
		static_assert(sizeof(Addr) == 4, "AARP's AppleTalk address");

		struct Packet {
			Tdl::be16	hw_type;	/* 1: Ethernet */
			Tdl::be16	proto_type;	/* 0x809b: AppleTalk */
			uint8_t		hw_len;		/* 6 */
			uint8_t		proto_len;	/* 4 */
			Tdl::be16	function;
			uint8_t		sha[6];		/* the sender's */
			Addr		spa;
			uint8_t		tha[6];		/* the target's: zeros in a request or a probe */
			Addr		tpa;
		};
		static_assert(sizeof(Packet) == 28, "AARP packet");

		/* Return the packet at skb's data, or nullptr if it isn't an AARP packet for
		 * Ethernet and AppleTalk. Cut the Skb at the packet's end.
		 */
		const Packet *	check(Skb *skb);

		/* Add a packet at the end of skb's data, which is empty, and return it */
		Packet *	put(Skb *skb, AarpFunction function, const uint8_t sha[6],
				    NodeAddr spa, const uint8_t tha[6], NodeAddr tpa);

		/*
		 * The box's AARP on Ethernet: the table of the addresses it knows (the AARP
		 * cache), and the box's Ethernet addresses, the AppleTalk addresses it holds
		 * on the network, all under its one Ethernet hardware address. Entry BOX
		 * (0) is the box's own; entry 1 + i is the NAT's slot i, the address
		 * Ethernet sees for a machine on the cable.
		 *
		 * The table learns from AARP responses to the box and requests for its
		 * addresses, and, with gleaning on (aarp.cpp), from any AARP request or
		 * response and from DDP frames whose source is on the network's range. An
		 * entry silent for AGE_S leaves the table. resolve() never waits: for an
		 * address the table doesn't know, it sends a request and the caller drops
		 * its frame.
		 *
		 * The box takes each of its addresses as an EtherTalk node does: PROBES
		 * probes, PROBE_US apart, then the address is the box's if nobody answered,
		 * and the box answers requests and probes for it from then on. An answer
		 * while probing makes it try another address. So does an AARP request or
		 * response, or a DDP frame (glean()), from another Ethernet address with an
		 * address the box holds as its source: the probes missed that machine.
		 *
		 * The caller feeds it what arrives, and polls it, from one loop, passing the
		 * time; it sends through EthDev, with Skbs from the pool it was given.
		 */
		class Resolver {
		public:
			static const unsigned int CACHE = AT_AARP_CACHE;
			/* The box's Ethernet addresses: its own, and one per NAT slot */
			static const unsigned int ETH_ADDRS = 1 + AT_NAT_SLOTS;
			static const unsigned int BOX = 0;
			static const unsigned int PROBES = 10;
			static const uint64_t PROBE_US = 200000;
			static const uint32_t AGE_S = 300;

			enum State {
				State_Free,
				State_Probing,
				State_Held,
			};

			Resolver(SkbPool *pool);

			/* Start, with the box's Ethernet hardware address, from empty */
			void		start(const uint8_t mac[6]);

			/* Set the network's range, which the box's addresses and gleaning
			 * use: the router's, or the startup range without one
			 */
			void		set_range(uint16_t lo, uint16_t hi);

			/* Start taking Ethernet address i, a free one, in the range: hint
			 * first if it lies in it (0.0 for none)
			 */
			void		add_eth_addr(unsigned int i, NodeAddr hint, uint64_t now);

			/* Give Ethernet address i up */
			void		remove_eth_addr(unsigned int i);

			/* Return Ethernet address i's state, and the address it holds or
			 * probes
			 */
			inline State	eth_addr_state(unsigned int i) const
			{
				return (State)m_eth[i].state;
			}
			inline NodeAddr	eth_addr(unsigned int i) const	{ return m_eth[i].addr; }

			/* Return the index of the Ethernet address the box holds at addr,
			 * or -1
			 */
			int		find_eth_addr(NodeAddr addr) const;

			/* Return the Ethernet hardware address to send addr's frames to, or
			 * nullptr if the table doesn't know it: then send a request for it,
			 * from the box's own address
			 */
			const uint8_t *	resolve(NodeAddr addr);

			/* Handle an AARP packet that arrived */
			void		input(const Packet *p, uint64_t now);

			/* Look at the source of a DDP frame that arrived, addr at the
			 * Ethernet hardware address mac: give the address up if the box
			 * holds it, and learn it when gleaning is on
			 */
			void		glean(NodeAddr addr, const uint8_t mac[6], uint64_t now);

			/* Send the probes that are due, and age the table */
			void		poll(uint64_t now);

			inline unsigned int known() const	{ return m_table.count(); }

		private:
			struct Entry {
				uint8_t		mac[6];
				uint32_t	heard_s;
			};

			struct EthAddr {
				uint8_t		state;
				uint8_t		probes;		/* sent so far */
				NodeAddr	addr;
				uint64_t	next_us;	/* when the next one is due */
			};

			void		learn(NodeAddr addr, const uint8_t mac[6], uint64_t now,
					      bool replace);
			void		pick(EthAddr *e);
			void		probe(EthAddr *e, uint64_t now);
			void		lost(NodeAddr addr, const uint8_t mac[6], uint64_t now);
			bool		taken(NodeAddr addr) const;
			void		send(AarpFunction function, const uint8_t *dst,
					     NodeAddr spa, const uint8_t *tha, NodeAddr tpa);

			SkbPool *	m_pool;
			uint8_t		m_mac[6];
			uint16_t	m_lo, m_hi;
			Tdl::SimpleHashTable<Entry, CACHE> m_table;
			EthAddr		m_eth[ETH_ADDRS];
			uint64_t	m_next_age;
		};
	}

} /* namespace At */

#endif /* __AT_AARP_H */
