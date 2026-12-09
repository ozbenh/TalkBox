/*
 * AppleTalk frames in the simulator (net/appletalk/eth_dev.h): a test hands frames in
 * with Sim::eth_rx(), and send() hands each frame to Sim::eth_tx, or fails. The NAT's
 * bench will put them on a TAP.
 */
#include <cstring>

#include "net/appletalk/eth_dev.h"
#include "at_eth_dev_sim.h"

static At::EthDev::Stats s_stats;

void (*Sim::eth_tx)(const Skb *skb);

static SkbQueues *s_q;

bool Sim::eth_rx(const uint8_t *frame, unsigned int len)
{
	Skb *skb = s_q ? s_q->armed.pop() : nullptr;

	if (!skb || len > At::EthDev::FRAME_MAX) {
		s_stats.rx_no_skb += s_q && !skb;
		if (skb)
			s_q->armed.push(skb);
		return false;
	}
	skb->reset(0);
	memcpy(skb->put(len), frame, len);
	s_stats.rx_frames++;
	s_q->received.push(skb);
	return true;
}

void At::EthDev::open(SkbQueues *q)
{
	s_q = q;
}

void At::EthDev::close()
{
	s_q = nullptr;
}

bool At::EthDev::multicast(const uint8_t mac[6], bool join)
{
	return true;
}

void At::EthDev::send(Skb *skb)
{
	if (skb->len() < FRAME_MIN) {
		unsigned int pad = FRAME_MIN - skb->len();

		if (skb->tailroom() >= pad)
			memset(skb->put(pad), 0, pad);
	}
	if (Sim::eth_tx) {
		Sim::eth_tx(skb);
		s_stats.tx_frames++;
		skb->status = Skb::Status_Sent;
	} else {
		s_stats.tx_errors++;
		skb->status = Skb::Status_NoRoute;
	}
	skb->free();
}

const At::EthDev::Stats *At::EthDev::stats()
{
	return &s_stats;
}
