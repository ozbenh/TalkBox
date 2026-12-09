#ifndef __AT_ATP_H
#define __AT_ATP_H

/*
 * ATP, AppleTalk's transactions: a request (TReq), up to eight response packets (TResp),
 * and a release (TRel) for exactly-once transactions. ZIP's zone queries, ASP and PAP run
 * over it.
 */

#include <cstdint>
#include <cstring>

#include "tdl_endian.h"

#include "net/skb.h"

namespace At {

	namespace Atp {

		struct Header {
			uint8_t		ctl;		/* the function and its flags */
			uint8_t		seq;		/* TReq: the bitmap of wanted packets;
							 * TResp: this packet's number */
			Tdl::be16	tid;		/* the transaction ID */
			uint8_t		user[4];	/* for the protocol above */
		};
		static_assert(sizeof(Header) == 8, "ATP header");

		/* The ctl byte: the function in the top two bits, then the flags */
		static const uint8_t FUNCTION_MASK = 0xc0;
		static const uint8_t TREQ = 0x40;
		static const uint8_t TRESP = 0x80;
		static const uint8_t TREL = 0xc0;
		static const uint8_t XO = 0x20;		/* exactly once */
		static const uint8_t EOM = 0x10;	/* TResp: the last packet */
		static const uint8_t STS = 0x08;	/* send transaction status */

		/* The most data a packet holds */
		static const unsigned int DATA_MAX = 578;

		/* Return the header at skb's data, or nullptr if the Skb is too short */
		inline const Header *check(Skb *skb)
		{
			return skb->len() < sizeof(Header) ? nullptr :
							     (const Header *)skb->data();
		}

		/* Add a header in front of skb's data, and return it */
		inline Header *push(Skb *skb, uint8_t ctl, uint8_t seq, uint16_t tid,
				    const uint8_t user[4])
		{
			Header *h = (Header *)skb->push(sizeof(Header));

			h->ctl = ctl;
			h->seq = seq;
			h->tid = tid;
			memcpy(h->user, user, 4);
			return h;
		}
	}

} /* namespace At */

#endif /* __AT_ATP_H */
