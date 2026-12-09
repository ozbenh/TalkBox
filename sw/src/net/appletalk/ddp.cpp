/*
 * DDP's headers (ddp.h)
 */
#include "ddp.h"

namespace At {

	Ddp::Long *Ddp::check_long(Skb *skb)
	{
		if (skb->len() < sizeof(Long))
			return nullptr;

		Long *h = (Long *)skb->data();
		unsigned int len = h->length();

		if (len < sizeof(Long) || len > skb->len() || len > sizeof(Long) + DATA_MAX)
			return nullptr;
		skb->trim(len);
		if (h->cksum && checksum(h, len) != h->cksum)
			return nullptr;
		return h;
	}

	Ddp::Short *Ddp::check_short(Skb *skb)
	{
		if (skb->len() < sizeof(Short))
			return nullptr;

		Short *h = (Short *)skb->data();
		unsigned int len = h->length();

		if (len < sizeof(Short) || len > skb->len() || len > sizeof(Short) + DATA_MAX)
			return nullptr;
		skb->trim(len);
		return h;
	}

	uint16_t Ddp::checksum(const Long *h, unsigned int len)
	{
		/* Inside AppleTalk, chapter 4: add each byte, then rotate the sum left by
		 * one bit. A sum of 0 means "no checksum", so it goes out as 0xffff.
		 */
		const uint8_t *p = (const uint8_t *)h + 4;
		const uint8_t *end = (const uint8_t *)h + len;
		uint16_t sum = 0;

		while (p < end) {
			sum += *p++;
			sum = sum << 1 | sum >> 15;
		}
		return sum ? sum : 0xffff;
	}

	Ddp::Long *Ddp::push_long(Skb *skb, const SockAddr &dst, const SockAddr &src,
				  uint8_t type)
	{
		Long *h = (Long *)skb->push(sizeof(Long));

		h->len = skb->len();
		h->cksum = 0;
		h->set_dst(dst.addr);
		h->set_src(src.addr);
		h->dsock = dst.socket;
		h->ssock = src.socket;
		h->type = type;
		h->cksum = checksum(h, skb->len());
		return h;
	}

	Ddp::Short *Ddp::push_short(Skb *skb, uint8_t dsock, uint8_t ssock, uint8_t type)
	{
		Short *h = (Short *)skb->push(sizeof(Short));

		h->len = skb->len();
		h->dsock = dsock;
		h->ssock = ssock;
		h->type = type;
		return h;
	}

} /* namespace At */
