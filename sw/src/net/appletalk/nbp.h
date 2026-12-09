#ifndef __AT_NBP_H
#define __AT_NBP_H

/*
 * NBP, AppleTalk's names. A packet holds a function, a count of tuples and an ID, then
 * the tuples: each an address and an enumerator, then three names (object, type, zone),
 * each a length byte and up to NAME_MAX characters. A lookup (LkUp) carries one tuple,
 * the asker's address and the name it looks for; its reply carries one tuple per name
 * found. A node sends its lookup to a router as a broadcast request (BrRq).
 */

#include <cstdint>

#include "tdl_endian.h"

#include "net/skb.h"
#include "at.h"

namespace At {

	enum NbpFunction {
		Nbp_BrRq	= 1,
		Nbp_LkUp	= 2,
		Nbp_LkUpReply	= 3,
		Nbp_FwdReq	= 4,
	};

	namespace Nbp {

		struct Header {
			uint8_t		ctl;		/* the function, then the tuple count */
			uint8_t		id;

			inline unsigned int function() const	{ return ctl >> 4; }
			inline unsigned int count() const	{ return ctl & 0xf; }
		};
		static_assert(sizeof(Header) == 2, "NBP header");

		/* A tuple's address, before its names */
		struct TupleHead {
			Tdl::be16	net;
			uint8_t		node, socket;
			uint8_t		enumerator;

			inline NodeAddr	addr() const	{ return NodeAddr(net, node); }

			inline void set_addr(NodeAddr a)
			{
				net = a.net();
				node = a.node();
			}
		};
		static_assert(sizeof(TupleHead) == 5, "NBP tuple's address");

		static const unsigned int COUNT_MAX = 15;

		/* A tuple in a packet: its address, which the NAT rewrites in place, and its
		 * three names, each a length byte and the characters
		 */
		struct Tuple {
			TupleHead *	head;
			const uint8_t *	object;
			const uint8_t *	type;
			const uint8_t *	zone;
		};

		/* Read the tuple at p, in NBP data ending at end, into *t, and return the byte
		 * after it, or nullptr if the tuple runs past end or a name is too long
		 */
		uint8_t *	next_tuple(uint8_t *p, const uint8_t *end, Tuple *t);

		/* Add a header for function and id, with no tuples yet, at the end of skb's
		 * data, which is empty, and return it
		 */
		Header *	put_header(Skb *skb, NbpFunction function, uint8_t id);

		/* Add a tuple at the end of skb's data, after h and its tuples, and count it
		 * in h. The names are each a length byte and the characters. Return false if
		 * h holds COUNT_MAX tuples, a name is longer than NAME_MAX, or the Skb has no
		 * room.
		 */
		bool		put_tuple(Skb *skb, Header *h, const SockAddr &addr,
					  uint8_t enumerator, const uint8_t *object,
					  const uint8_t *type, const uint8_t *zone);
	}

} /* namespace At */

#endif /* __AT_NBP_H */
