/*
 * AppleTalk frames on the Pico W's Wi-Fi (eth_dev.h), beside lwIP.
 *
 * The receive side runs in the CYW43's async context: the driver hands
 * every frame to lwIP's ethernet_input(), which passes the ones of a type
 * it doesn't know to net_appletalk_input() (lwipopts.h). It copies what it
 * keeps into an armed Skb at once and frees the pbuf, so a frame waiting
 * for a slow Mac never holds lwIP's pool. The send side runs from the poll
 * loop, under lwIP's lock.
 */
#include <cstring>

#include "pico/cyw43_arch.h"
#include "lwip/pbuf.h"

#include "eth_dev.h"
#include "net_lwip_hooks.h"
#include "net/wifi.h"

/* The SNAP headers after LLC's aa aa 03: DDP's and AARP's */
static const uint8_t SNAP_DDP[5] = { 0x08, 0x00, 0x07, 0x80, 0x9b };
static const uint8_t SNAP_AARP[5] = { 0x00, 0x00, 0x00, 0x80, 0xf3 };

/* An 802.3 header, then LLC and SNAP */
static const unsigned int ETH_HDR = 14;
static const unsigned int SNAP_END = 22;

static At::EthDev::Stats s_stats;

/* The NAT's queues: the main loop sets them under lwIP's lock, the hook reads them */
static SkbQueues *s_appletalk;

extern "C" err_t net_appletalk_input(struct pbuf *p, struct netif *netif)
{
	uint8_t h[SNAP_END];
	SkbQueues *q = s_appletalk;

	if (!q || pbuf_copy_partial(p, h, sizeof(h), 0) != sizeof(h))
		return ERR_ARG;

	/* 802.3: a length where Ethernet II has its type */
	unsigned int len = h[12] << 8 | h[13];

	if (len >= 0x600 || h[14] != 0xaa || h[15] != 0xaa || h[16] != 0x03 ||
	    (memcmp(h + 17, SNAP_DDP, 5) && memcmp(h + 17, SNAP_AARP, 5)))
		return ERR_ARG;
	/* Cut the frame at the 802.3 length. Some senders count the padding up to 60
	 * bytes in it, so DDP packets keep that: their own header has the real length.
	 */
	if (ETH_HDR + len > p->tot_len)
		return ERR_ARG;
	if (ETH_HDR + len > At::EthDev::FRAME_MAX) {
		s_stats.rx_too_long++;
	} else if (Skb *skb = q->armed.pop()) {
		skb->reset(0);
		pbuf_copy_partial(p, skb->put(ETH_HDR + len), ETH_HDR + len, 0);
		s_stats.rx_frames++;
		q->received.push(skb);
	} else {
		s_stats.rx_no_skb++;
	}
	pbuf_free(p);
	return ERR_OK;
}

void At::EthDev::open(SkbQueues *q)
{
	cyw43_arch_lwip_begin();
	s_appletalk = q;
	cyw43_arch_lwip_end();
}

void At::EthDev::close()
{
	open(nullptr);
}

bool At::EthDev::multicast(const uint8_t mac[6], bool join)
{
	uint8_t addr[6];

	memcpy(addr, mac, sizeof(addr));
	return !cyw43_wifi_update_multicast_filter(&cyw43_state, addr, join);
}

void At::EthDev::send(Skb *skb)
{
	int err = -1;

	/* Pad to the shortest frame: the 802.3 length already says where the data ends */
	if (skb->len() < FRAME_MIN) {
		unsigned int pad = FRAME_MIN - skb->len();

		if (skb->tailroom() >= pad)
			memset(skb->put(pad), 0, pad);
	}
	if (Wifi::state() == Wifi::State_Up) {
		cyw43_arch_lwip_begin();
		err = cyw43_send_ethernet(&cyw43_state, CYW43_ITF_STA, skb->len(), skb->data(),
					  false);
		cyw43_arch_lwip_end();
	}
	if (err) {
		s_stats.tx_errors++;
		skb->status = Skb::Status_NoRoute;
	} else {
		s_stats.tx_frames++;
		skb->status = Skb::Status_Sent;
	}
	skb->free();
}

const At::EthDev::Stats *At::EthDev::stats()
{
	return &s_stats;
}
