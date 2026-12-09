#ifndef __AT_DDP_H
#define __AT_DDP_H

/*
 * DDP, AppleTalk's datagrams. A short header (5 bytes) only travels on LocalTalk, between
 * two nodes of the same network, after the LLAP header that holds the node IDs. A long
 * header (13 bytes) holds both full addresses and a checksum, and is the only one on
 * EtherTalk.
 *
 * The first 16 bits of both hold the hop count (4 bits, above 2 unused ones) and the
 * datagram's length, header included (10 bits).
 */

#include <cstdint>

#include "tdl_endian.h"

#include "net/skb.h"
#include "at.h"

namespace At {

	/* The DDP types: which protocol the data holds */
	enum DdpType {
		Ddp_Rtmp	= 1,	/* RTMP Data and Response */
		Ddp_Nbp		= 2,
		Ddp_Atp		= 3,
		Ddp_Aep		= 4,
		Ddp_RtmpRequest	= 5,
		Ddp_Zip		= 6,
		Ddp_Adsp	= 7,
	};

	/* The well-known sockets of the services the box speaks */
	enum Socket {
		Socket_Rtmp	= 1,	/* RTMP: routes, and a router's answers */
		Socket_Nbp	= 2,	/* NBP: names */
		Socket_Echo	= 4,	/* AEP: echoes */
		Socket_Zip	= 6,	/* ZIP: zones */
	};

	namespace Ddp {

		/* The most data a datagram holds */
		static const unsigned int DATA_MAX = 586;

		static const unsigned int LENGTH_MASK = 0x3ff;
		static const unsigned int HOPS_SHIFT = 10;
		static const unsigned int HOPS_MAX = 15;

		struct Short {
			Tdl::be16	len;		/* the length, no hop count */
			uint8_t		dsock, ssock, type;

			inline unsigned int length() const	{ return len & LENGTH_MASK; }
		};
		static_assert(sizeof(Short) == 5, "DDP short header");

		struct Long {
			Tdl::be16	len;		/* the hop count and the length */
			Tdl::be16	cksum;		/* 0 for none */
			Tdl::be16	dnet, snet;
			uint8_t		dnode, snode, dsock, ssock, type;

			inline unsigned int length() const	{ return len & LENGTH_MASK; }
			inline unsigned int hops() const	{ return len >> HOPS_SHIFT & 0xf; }

			inline NodeAddr	dst() const		{ return NodeAddr(dnet, dnode); }
			inline NodeAddr	src() const		{ return NodeAddr(snet, snode); }

			inline void set_dst(NodeAddr a)
			{
				dnet = a.net();
				dnode = a.node();
			}

			inline void set_src(NodeAddr a)
			{
				snet = a.net();
				snode = a.node();
			}
		};
		static_assert(sizeof(Long) == 13, "DDP long header");

		/* Return the long header at skb's data, or nullptr if the datagram is bad: a
		 * length under the header's or over what arrived, more than DATA_MAX of data,
		 * or a checksum that doesn't match. Cut the Skb at the datagram's length,
		 * which drops any padding.
		 */
		Long *		check_long(Skb *skb);

		/* The same for a short header */
		Short *		check_short(Skb *skb);

		/* Return DDP's checksum of a long datagram of len bytes at h: of every byte
		 * after the checksum field, never 0
		 */
		uint16_t	checksum(const Long *h, unsigned int len);

		/* Write h's checksum again after a change, unless it has none (0). The
		 * datagram's bytes follow h.
		 */
		inline void	update_checksum(Long *h)
		{
			if (h->cksum)
				h->cksum = checksum(h, h->length());
		}

		/* Add a long header in front of skb's data, for a datagram of type from src
		 * to dst, with a checksum, and return it
		 */
		Long *		push_long(Skb *skb, const SockAddr &dst, const SockAddr &src,
					  uint8_t type);

		/* Add a short header in front of skb's data, and return it */
		Short *		push_short(Skb *skb, uint8_t dsock, uint8_t ssock, uint8_t type);
	}

} /* namespace At */

#endif /* __AT_DDP_H */
