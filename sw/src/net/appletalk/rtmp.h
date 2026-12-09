#ifndef __AT_RTMP_H
#define __AT_RTMP_H

/*
 * RTMP, the routers' protocol. A router broadcasts RTMP Data every 10 s, and answers
 * RTMP Requests with an RTMP Response (both DDP type Ddp_Rtmp), or with its whole table
 * in RTMP Data for a Route Data Request (DDP type Ddp_RtmpRequest).
 *
 * Data and Response start with the router's network and node ID. On an extended network
 * the routing tuples follow, the first one the router's own network; on a nonextended
 * network, three bytes 00 00 82 come first. A tuple is nonextended (a network and its
 * distance, 3 bytes) or extended (a range, its distance with bit 7 set, and 0x82, 6
 * bytes).
 */

#include <cstdint>

#include "tdl_endian.h"

namespace At {

	enum RtmpFunction {
		Rtmp_Request		= 1,
		Rtmp_RdrSplit		= 2,	/* the table, minus what came through the asker */
		Rtmp_RdrNoSplit		= 3,	/* the whole table */
	};

	namespace Rtmp {

		struct Header {
			Tdl::be16	net;		/* the router's network */
			uint8_t		id_len;		/* in bits: 8 */
			uint8_t		id;		/* the router's node ID */
		};
		static_assert(sizeof(Header) == 4, "RTMP Data and Response header");

		struct Request {
			uint8_t		function;
		};

		/* The routing tuples */
		struct Tuple {
			Tdl::be16	net;
			uint8_t		distance;
		};
		static_assert(sizeof(Tuple) == 3, "RTMP nonextended tuple");

		struct ExtTuple {
			Tdl::be16	start;
			uint8_t		distance;	/* with EXTENDED set */
			Tdl::be16	end;
			uint8_t		version;
		};
		static_assert(sizeof(ExtTuple) == 6, "RTMP extended tuple");

		/* The version byte, which ends an extended tuple and the nonextended marker */
		static const uint8_t VERSION = 0x82;
		static const uint8_t EXTENDED = 0x80;
		static const uint8_t DISTANCE_MASK = 0x1f;

		/* A route from a tuple, in the CPU's byte order. A nonextended network's start
		 * and end are its number.
		 */
		struct Route {
			uint16_t	start, end;
			uint8_t		distance;	/* in hops */
			bool		extended;
		};

		/* Read the tuple at p, in RTMP data ending at end, into *r, and return the
		 * byte after it. Skip the nonextended network's marker. Return nullptr at the
		 * end of the data, or if a tuple runs past it.
		 */
		const uint8_t *	next_route(const uint8_t *p, const uint8_t *end, Route *r);
	}

} /* namespace At */

#endif /* __AT_RTMP_H */
