#ifndef __AT_ELAP_H
#define __AT_ELAP_H

/*
 * EtherTalk Phase 2's link header, on Wi-Fi as on Ethernet: an 802.3 header (two MAC
 * addresses and a length) followed by LLC (aa aa 03) and a SNAP header that says DDP or
 * AARP.
 */

#include <cstdint>

#include "tdl_endian.h"

#include "net/skb.h"

namespace At {

	enum ElapProto {
		Elap_None,		/* not an AppleTalk frame */
		Elap_Ddp,
		Elap_Aarp,
	};

	namespace Elap {

		struct Header {
			uint8_t		dst[6];
			uint8_t		src[6];
			Tdl::be16	length;		/* from the LLC header on */
			uint8_t		dsap, ssap, ctrl;
			uint8_t		snap[5];
		};
		static_assert(sizeof(Header) == 22, "802.3, LLC and SNAP");

		/* AppleTalk's broadcast address: every EtherTalk node listens to it */
		inline constexpr uint8_t BROADCAST[6] = { 0x09, 0x00, 0x07, 0xff, 0xff, 0xff };

		/* Look at the frame at skb's data, and return what it carries, or Elap_None if
		 * it isn't an EtherTalk Phase 2 frame or the 802.3 length runs past what
		 * arrived. Cut the Skb at the 802.3 length. Some senders count the padding in
		 * it: the DDP header has the packet's own length.
		 */
		ElapProto	check(Skb *skb);

		/* Add the link header in front of skb's data, for a frame from src to dst
		 * that carries proto, and return it
		 */
		Header *	push(Skb *skb, const uint8_t dst[6], const uint8_t src[6],
				     ElapProto proto);
	}

} /* namespace At */

#endif /* __AT_ELAP_H */
