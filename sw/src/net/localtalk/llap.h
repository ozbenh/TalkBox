#ifndef __LT_LLAP_H
#define __LT_LLAP_H

/*
 * LocalTalk's link access protocol, LLAP: what the receiver, the sender, the framing and
 * the send test share.
 *
 * A packet starts with three bytes: the destination node, the source node, and the type.
 * Types below 0x80 carry DDP, the others are control frames, with nothing after the type.
 */

#include <cstdint>

namespace Lt {

	/* The bit rate on the line */
	static const unsigned int BIT_RATE = 230400;

	/* A packet's longest: the three header bytes and 600 of data */
	static const unsigned int PACKET_MAX = 603;

	/* The inter-dialog gap, and a slot of the random wait after it, in us */
	static const unsigned int IDG_US = 400;
	static const unsigned int SLOT_US = 100;

	/* The inter-frame gap, in us: the longest from one frame's end to the end of the next
	 * frame's destination byte, within a dialog
	 */
	static const unsigned int IFG_US = 200;

	/* How many times a sender may defer to others, or collide, before it gives up on a
	 * packet
	 */
	static const unsigned int MAX_DEFERS = 32;
	static const unsigned int MAX_COLLISIONS = 32;

	/* The broadcast node ID */
	static const uint8_t NODE_BROADCAST = 0xff;

	/* The header's bytes */
	static const unsigned int HDR_DST = 0;
	static const unsigned int HDR_SRC = 1;
	static const unsigned int HDR_TYPE = 2;

	/* The types */
	static const uint8_t LLAP_CONTROL = 0x80;	/* the control frames' types have it */

	enum LlapType {
		Llap_DdpShort	= 0x01,
		Llap_DdpLong	= 0x02,
		Llap_Enq	= 0x81,
		Llap_Ack	= 0x82,
		Llap_Rts	= 0x84,
		Llap_Cts	= 0x85,
	};

} /* namespace Lt */

#endif /* __LT_LLAP_H */
