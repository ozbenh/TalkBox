#ifndef __SIM_AT_ETH_DEV_SIM_H
#define __SIM_AT_ETH_DEV_SIM_H

/*
 * The simulator's AppleTalk frames (at_eth_dev_sim.cpp): a test's view of what the box
 * sends, and a way to hand it frames. They live with the simulation's other names (sim.h),
 * so that a test on the LocalTalk bench reaches both as Sim::.
 */

#include "net/skb.h"
#include "sim.h"

namespace Tdl { namespace Sim {

	/* With it set, At::EthDev::send() calls it with each frame, padded, before it frees
	 * the Skb, and counts the frame sent; without, the send fails
	 */
	extern void (*eth_tx)(const Skb *skb);

	/* Hand the box a frame of len bytes, from its Ethernet header, as the device
	 * receives one after At::EthDev::open(): into an armed Skb, on the received
	 * queue. Return false if it was dropped: closed, or no Skb armed.
	 */
	bool	eth_rx(const uint8_t *frame, unsigned int len);

} } /* namespace Tdl::Sim */

#endif /* __SIM_AT_ETH_DEV_SIM_H */
