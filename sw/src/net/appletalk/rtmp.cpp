/*
 * RTMP's packets (rtmp.h)
 */
#include "rtmp.h"

namespace At {

	const uint8_t *Rtmp::next_route(const uint8_t *p, const uint8_t *end, Route *r)
	{
		const Tuple *t = (const Tuple *)p;

		/* The marker that a nonextended network's Data carries before its tuples */
		if (end - p >= (int)sizeof(Tuple) && !t->net && t->distance == VERSION)
			t++;
		if (end - (const uint8_t *)t < (int)sizeof(Tuple))
			return nullptr;
		r->start = t->net;
		r->distance = t->distance & DISTANCE_MASK;
		r->extended = t->distance & EXTENDED;
		if (!r->extended) {
			r->end = r->start;
			return (const uint8_t *)(t + 1);
		}

		const ExtTuple *x = (const ExtTuple *)t;

		if (end - (const uint8_t *)x < (int)sizeof(ExtTuple))
			return nullptr;
		r->end = x->end;
		return (const uint8_t *)(x + 1);
	}

} /* namespace At */
