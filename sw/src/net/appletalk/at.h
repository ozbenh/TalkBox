#ifndef __AT_AT_H
#define __AT_AT_H

/*
 * AppleTalk: what its protocols' headers share. Each protocol has a header of its own
 * here (elap.h, aarp.h, ddp.h, rtmp.h, zip.h, nbp.h, atp.h), with structs that overlay
 * the packet in an Skb, and functions that check a received packet and build one.
 *
 * The structs hold multi-byte fields as Tdl::be16 and Tdl::be32 (tdl_endian.h), so code
 * reads and writes them as numbers, and they sit at any offset in an Skb.
 *
 * A received packet climbs the layers: each layer's check() looks at the header at the
 * Skb's data, and the caller pulls the header off to reach the next layer. A built packet
 * goes the other way: the caller resets an Skb to HEADROOM, puts the data in, and each
 * layer's push() adds its header in front, innermost first.
 */

#include <cstdint>

/*
 * Sizes to tune, until the build has a configuration file of its own
 */

/* The AARP cache: how many Ethernet machines the box remembers, a power of two. The
 * cache holds a sixteenth fewer, and replaces the one heard from longest ago when full.
 */
#define AT_AARP_CACHE	64

/* The NAT's slots: how many machines on the cable it gives an Ethernet address to. The
 * NAT looks a slot up with a loop over them all.
 */
#define AT_NAT_SLOTS	4

namespace At {

	/* Room in front of a packet the box builds, for the deepest stack of headers: an
	 * 802.3 header with LLC and SNAP (22), a long DDP header (13) and ATP's (8)
	 */
	static const unsigned int HEADROOM = 48;

	/*
	 * An AppleTalk node address, network.node, in the CPU's byte order: one word, the
	 * network above the node ID. Packets hold their addresses in their own fields; this
	 * is for the code, and the key of the tables that look addresses up.
	 */
	class NodeAddr {
	public:
		constexpr NodeAddr() : m_v(0) {}
		constexpr NodeAddr(uint16_t net, uint8_t node)
			: m_v((uint32_t)net << 8 | node) {}

		constexpr uint16_t	net() const	{ return m_v >> 8; }
		constexpr uint8_t	node() const	{ return m_v & 0xff; }

		/* The word itself, 0 for 0.0, which no machine holds */
		constexpr uint32_t	value() const	{ return m_v; }

		constexpr bool operator==(NodeAddr a) const	{ return m_v == a.m_v; }
		constexpr bool operator!=(NodeAddr a) const	{ return m_v != a.m_v; }

	private:
		uint32_t	m_v;
	};

	/* An AppleTalk socket address: a node address and a socket number */
	struct SockAddr {
		NodeAddr	addr;
		uint8_t		socket;
	};

	/* The broadcast node ID, and the network number that means "this network" */
	static const uint8_t NODE_BROADCAST = 0xff;
	static const uint16_t NET_ANY = 0;

	/* The longest name: an NBP object, type or zone, or a ZIP zone */
	static const unsigned int NAME_MAX = 32;

	/* Return the byte after the name at p, a length byte then that many characters, or
	 * nullptr if the name is longer than NAME_MAX or runs past end
	 */
	inline const uint8_t *next_name(const uint8_t *p, const uint8_t *end)
	{
		if (p >= end || p[0] > NAME_MAX || end - p - 1 < p[0])
			return nullptr;
		return p + 1 + p[0];
	}

} /* namespace At */

#endif /* __AT_AT_H */
