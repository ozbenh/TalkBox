/*
 * NBP's packets (nbp.h)
 */
#include <cstring>

#include "nbp.h"

namespace At {

	uint8_t *Nbp::next_tuple(uint8_t *p, const uint8_t *end, Tuple *t)
	{
		if (end - p < (int)sizeof(TupleHead))
			return nullptr;
		t->head = (TupleHead *)p;
		t->object = p + sizeof(TupleHead);
		if (!(t->type = next_name(t->object, end)) ||
		    !(t->zone = next_name(t->type, end)))
			return nullptr;

		const uint8_t *after = next_name(t->zone, end);

		/* The same byte as after, writable as p is */
		return after ? p + (after - p) : nullptr;
	}

	Nbp::Header *Nbp::put_header(Skb *skb, NbpFunction function, uint8_t id)
	{
		Header *h = (Header *)skb->put(sizeof(Header));

		h->ctl = function << 4;
		h->id = id;
		return h;
	}

	bool Nbp::put_tuple(Skb *skb, Header *h, const SockAddr &addr, uint8_t enumerator,
			    const uint8_t *object, const uint8_t *type, const uint8_t *zone)
	{
		unsigned int len = sizeof(TupleHead) + 3 + object[0] + type[0] + zone[0];

		if (h->count() == COUNT_MAX || skb->tailroom() < len || object[0] > NAME_MAX ||
		    type[0] > NAME_MAX || zone[0] > NAME_MAX)
			return false;

		TupleHead *t = (TupleHead *)skb->put(sizeof(TupleHead));

		t->net = addr.addr.net();
		t->node = addr.addr.node();
		t->socket = addr.socket;
		t->enumerator = enumerator;
		memcpy(skb->put(1 + object[0]), object, 1 + object[0]);
		memcpy(skb->put(1 + type[0]), type, 1 + type[0]);
		memcpy(skb->put(1 + zone[0]), zone, 1 + zone[0]);
		h->ctl++;
		return true;
	}

} /* namespace At */
