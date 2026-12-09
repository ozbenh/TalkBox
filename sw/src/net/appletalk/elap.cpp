/*
 * EtherTalk's link header (elap.h)
 */
#include <cstring>

#include "elap.h"

namespace At {

	/* LLC's header for SNAP, then SNAP's for DDP and for AARP */
	static const uint8_t LLC_SNAP[3] = { 0xaa, 0xaa, 0x03 };
	static const uint8_t SNAP_DDP[5] = { 0x08, 0x00, 0x07, 0x80, 0x9b };
	static const uint8_t SNAP_AARP[5] = { 0x00, 0x00, 0x00, 0x80, 0xf3 };

	/* An 802.3 length below this is a length; from it on, an Ethernet II type */
	static const unsigned int ETHERTYPE_MIN = 0x600;

	/* The 802.3 header before the length's count starts */
	static const unsigned int MAC_HDR = 14;

	ElapProto Elap::check(Skb *skb)
	{
		if (skb->len() < sizeof(Header))
			return Elap_None;

		const Header *h = (const Header *)skb->data();
		unsigned int len = h->length;

		if (len >= ETHERTYPE_MIN || len < sizeof(Header) - MAC_HDR ||
		    MAC_HDR + len > skb->len() || memcmp(&h->dsap, LLC_SNAP, 3))
			return Elap_None;

		ElapProto proto;

		if (!memcmp(h->snap, SNAP_DDP, 5))
			proto = Elap_Ddp;
		else if (!memcmp(h->snap, SNAP_AARP, 5))
			proto = Elap_Aarp;
		else
			return Elap_None;
		skb->trim(MAC_HDR + len);
		return proto;
	}

	Elap::Header *Elap::push(Skb *skb, const uint8_t dst[6], const uint8_t src[6],
				 ElapProto proto)
	{
		Header *h = (Header *)skb->push(sizeof(Header));

		memcpy(h->dst, dst, 6);
		memcpy(h->src, src, 6);
		h->length = skb->len() - MAC_HDR;
		memcpy(&h->dsap, LLC_SNAP, 3);
		memcpy(h->snap, proto == Elap_Aarp ? SNAP_AARP : SNAP_DDP, 5);
		return h;
	}

} /* namespace At */
