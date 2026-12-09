#ifndef __LT_MAC_H
#define __LT_MAC_H

/*
 * A scripted Mac on the LocalTalk bench (lt_bench.h): it sends on one
 * pair with its transmitter (scc_tx.h), and hears TalkBox on the other
 * with its receiver (scc_rx.h). It answers an RTS or an ENQ for its node
 * 20 us after hearing it, sends its own packets with RTS, CTS and data,
 * and answers an NBP lookup with one name, "Mac:Macintosh@*".
 */

#include <cstring>
#include <vector>

#include "lt_bench.h"

struct Mac : public SccRx::Client {
	Mac(LtBench *w, bool on_b, uint8_t node)
		: w(w), tx(&w->sim, on_b ? &w->b : &w->a), rx(&w->sim, on_b ? &w->a : &w->b, this),
		  node(node), answer_rts(true), answer_enq(true), delay(Sim::us(20)),
		  waiting(false), rts_end(0)
	{
	}

	/* Send packet: an RTS, and the data when the CTS comes */
	void send(const std::vector<uint8_t> &p)
	{
		std::vector<uint8_t> rts = lt_packet(p[0], node, Lt::Llap_Rts);

		pending = p;
		waiting = true;
		tx.send(w->sim.now(), rts.data(), rts.size());
		/* The last cell's end: the driver holds a while after */
		rts_end = tx.done() - tx.config()->hold;
	}

	void answer(const std::vector<uint8_t> &p)
	{
		tx.send(w->sim.now() + delay, p.data(), p.size());
	}

	virtual void burst(const SccRx::Burst *b)
	{
		if (!b->r.good || b->data.size() < 5)
			return;

		uint8_t dst = b->data[0], src = b->data[1], type = b->data[2];

		heard.push_back(type);
		switch (type) {
		case Lt::Llap_Rts:
			if (dst == node && answer_rts) {
				answer(lt_packet(src, node, Lt::Llap_Cts));
				cts_given++;
			}
			break;
		case Lt::Llap_Enq:
			enqs.push_back(dst);
			if (dst == node && answer_enq)
				answer(lt_packet(node, node, Lt::Llap_Ack));
			break;
		case Lt::Llap_Cts:
			if (dst == node && waiting) {
				cts_at = b->start;
				waiting = false;
				answer(pending);
			}
			break;
		default:
			if (type & Lt::LLAP_CONTROL)
				break;
			if (dst == node || dst == Lt::NODE_BROADCAST)
				got.push_back(std::vector<uint8_t>(b->data.begin(),
								   b->data.end() - 2));
			if (dst == node)
				lookup(b->data);
			break;
		}
	}

	/* Answer an NBP lookup to the names socket with one name, "Mac:Macintosh@*" */
	void lookup(const std::vector<uint8_t> &d)
	{
		if (d.size() < 15 || d[2] != Lt::Llap_DdpShort || d[5] != 2 || d[7] != 2 ||
		    d[8] >> 4 != 2)
			return;

		std::vector<uint8_t> r = { d[1], node, Lt::Llap_DdpShort, 0, 0, d[13], 2, 2,
					   3 << 4 | 1, d[9], 0, 0, node, 2, 0 };
		for (const char *str : { "Mac", "Macintosh", "*" }) {
			r.push_back(strlen(str));
			r.insert(r.end(), str, str + strlen(str));
		}
		r[4] = r.size() - 3;
		send(r);
	}

	LtBench *	w;
	SccTx		tx;
	SccRx		rx;
	uint8_t		node;
	bool		answer_rts, answer_enq;
	Sim::time_ps_t	delay;
	std::vector<uint8_t> pending;
	bool		waiting;
	Sim::time_ps_t	rts_end;
	Sim::time_ps_t	cts_at = 0;
	unsigned int	cts_given = 0;
	std::vector<uint8_t> heard;		/* the types of TalkBox's frames */
	std::vector<uint8_t> enqs;		/* the ENQs' node IDs */
	std::vector<std::vector<uint8_t>> got;	/* data packets, the FCS off */
};

#endif /* __LT_MAC_H */
