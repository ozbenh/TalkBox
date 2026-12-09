#ifndef __AT_ETH_DEV_H
#define __AT_ETH_DEV_H

/*
 * The Ethernet device's AppleTalk side, on Wi-Fi: EtherTalk Phase 2 frames, for the NAT,
 * beside lwIP's IP on the one interface. The cable's side is the LocalTalk Engine.
 * net/wifi.h says whether the link is up, and gives the address and the MAC; net/udp.h
 * has the UDP sockets, and net/manager.h runs the LocalTalk modes.
 *
 * Frames cross the boundary in Skbs (net/skb.h), never in lwIP's pbufs: the receive side
 * copies each into an Skb from the client's armed queue and pushes it on the received
 * queue; the send side copies the Skb out and frees it.
 *
 * One implementation per build: eth_dev_pico.cpp on the Pico (the receive side runs in
 * the CYW43's async context), sim/at_eth_dev_sim.cpp in the simulator (frames out to a test).
 */

#include <cstdint>

#include "net/skb.h"

namespace At {
namespace EthDev {

	/* The longest AppleTalk frame: an 802.3 header, LLC and SNAP, DDP's 13 bytes and 586
	 * of data
	 */
	static const unsigned int FRAME_MAX = 621;
	/* The shortest frame on the wire */
	static const unsigned int FRAME_MIN = 60;

	/* From open() on, the receive side fills Skbs from q->armed with each AppleTalk
	 * frame (802.3, SNAP DDP or AARP) from its Ethernet header on, cuts it at the 802.3
	 * length, and pushes them on q->received. With none armed, it drops the frame and
	 * counts it. Some senders count the padding up to 60 bytes in the 802.3 length (an
	 * AppleTalk router does): take a DDP packet's length from its DDP header.
	 */
	void		open(SkbQueues *q);
	void		close();

	/* Let a multicast address through the chip's filter, or stop. It blocks for about
	 * 50 ms: call it rarely, from the poll loop.
	 */
	bool		multicast(const uint8_t mac[6], bool join);

	/* Send skb, the whole frame from its Ethernet header, from the poll loop, padded
	 * to FRAME_MIN. The driver copies it; then the device frees the skb, with its
	 * status.
	 */
	void		send(Skb *skb);

	/* What the frames' receive and send sides counted, for the Info page */
	struct Stats {
		uint32_t	rx_frames, rx_no_skb, rx_too_long;
		uint32_t	tx_frames, tx_errors;
	};
	const Stats *	stats();

} /* namespace EthDev */
} /* namespace At */

#endif /* __AT_ETH_DEV_H */
