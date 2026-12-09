/*
 * The box's AppleTalk port on Wi-Fi (At::EthPort), with frames in and out of the
 * simulator's Ethernet device: a router that answers GetNetInfo and broadcasts RTMP
 * Data, the routes and the zone list, a Mac that asks AARP for the box, DDP frames to
 * learn from, frames to drop, and a stop.
 */
#include <cstdio>
#include <cstring>
#include <vector>

#include "net/skb.h"
#include "net/appletalk/at.h"
#include "net/appletalk/elap.h"
#include "net/appletalk/ddp.h"
#include "net/appletalk/atp.h"
#include "net/appletalk/aarp.h"
#include "net/appletalk/zip.h"
#include "net/appletalk/eth_dev.h"
#include "net/appletalk/eth_port.h"
#include "sim/at_eth_dev_sim.h"

#include "check.h"

using namespace At;

static const uint8_t MAC_US[6] = { 0x98, 0xfe, 0x54, 0x1a, 0x93, 0xff };
static const uint8_t MAC_ROUTER[6] = { 0xa8, 0xb8, 0xe0, 0x0a, 0xb0, 0x99 };
static const uint8_t MAC_MAC[6] = { 0x00, 0x05, 0x02, 0x11, 0x22, 0x33 };
static const uint8_t MAC_OTHER[6] = { 0x00, 0x05, 0x02, 0x44, 0x55, 0x66 };
static const uint8_t ZERO[6] = {};

static const uint64_t S = 1000000;

/* The test's own Skbs, to build frames in */
static SkbPool s_pool(4, 0);

static std::vector<std::vector<uint8_t>> s_sent;

static void capture(const Skb *skb)
{
	s_sent.emplace_back(skb->data(), skb->data() + skb->len());
}

/* Build a frame with fill(), from src to dst, and hand it to the box */
template <typename F>
static bool deliver(const uint8_t dst[6], const uint8_t src[6], ElapProto proto, F fill)
{
	Skb *skb = s_pool.alloc();

	skb->reset(HEADROOM);
	fill(skb);
	Elap::push(skb, dst, src, proto);

	bool ok = Sim::eth_rx(skb->data(), skb->len());

	skb->free();
	return ok;
}

static void ddp(const uint8_t src_mac[6], const SockAddr &dst, const SockAddr &src,
		uint8_t type, const uint8_t *data, unsigned int len)
{
	deliver(Elap::BROADCAST, src_mac, Elap_Ddp, [&](Skb *skb) {
		memcpy(skb->put(len), data, len);
		Ddp::push_long(skb, dst, src, type);
	});
}

/* The router, 1000.11: answers a Route Data Request with two routes, and the zone list
 * request with QNas and Lab
 */
static void router_tables(const std::vector<uint8_t> &f)
{
	const Ddp::Long *h = (const Ddp::Long *)(f.data() + 22);
	SockAddr dst = { { h->snet, h->snode }, h->ssock };

	if (h->type == Ddp_RtmpRequest) {
		static const uint8_t d[] = { 0x03, 0xe8, 0x08, 0x0b, 0x03, 0xe8, 0x80, 0x03, 0xe8,
					     0x82, 0x07, 0xd0, 0x81, 0x07, 0xd5, 0x82 };
		SockAddr src = { { 1000, 11 }, Socket_Rtmp };

		ddp(MAC_ROUTER, dst, src, Ddp_Rtmp, d, sizeof(d));
	}
	if (h->type == Ddp_Atp && h->dsock == Socket_Zip) {
		const Atp::Header *a = (const Atp::Header *)(h + 1);
		static const uint8_t names[] = "\x04QNas\x03Lab";
		static const uint8_t user[4] = { 1, 0, 0, 2 };
		SockAddr src = { { 1000, 11 }, Socket_Zip };

		deliver(MAC_US, MAC_ROUTER, Elap_Ddp, [&](Skb *skb) {
			memcpy(skb->put(sizeof(names) - 1), names, sizeof(names) - 1);
			Atp::push(skb, Atp::TRESP | Atp::EOM, 0, a->tid, user);
			Ddp::push_long(skb, dst, src, Ddp_Atp);
		});
	}
}

/* The router, 1000.11: answers GetNetInfo, with the zone QNas, and the requests for its
 * tables
 */
static void router_answers(const std::vector<uint8_t> &f)
{
	if (f.size() < 22 + 13 + 1 || f[21] != 0x9b)
		return;
	router_tables(f);
	if (f.size() < 22 + 13 + 7 || f[22 + 12] != Ddp_Zip || f[22 + 13] != Zip_GetNetInfo)
		return;

	static const uint8_t reply[] = {
		Zip_GetNetInfoReply, Zip::GNI_ZONE_INVALID, 0x03, 0xe8, 0x03, 0xe8,
		0,						/* the zone asked: none */
		6, 0x09, 0x00, 0x07, 0x00, 0x00, 0x4c,		/* the multicast address */
		4, 'Q', 'N', 'a', 's',				/* the default zone */
	};
	SockAddr dst = { { 0, NODE_BROADCAST }, Socket_Zip };
	SockAddr src = { { 1000, 11 }, Socket_Zip };

	ddp(MAC_ROUTER, dst, src, Ddp_Zip, reply, sizeof(reply));
}

static void router_rtmp()
{
	static const uint8_t d[] = { 0x03, 0xe8, 0x08, 0x0b, 0x03, 0xe8, 0x80, 0x03, 0xe8, 0x82 };
	SockAddr dst = { { 0, NODE_BROADCAST }, Socket_Rtmp };
	SockAddr src = { { 1000, 11 }, Socket_Rtmp };

	ddp(MAC_ROUTER, dst, src, Ddp_Rtmp, d, sizeof(d));
}

/* Run the port every 10 ms for us, with the router answering what it sends */
static void run(EthPort *port, uint64_t *now, uint64_t us)
{
	for (uint64_t end = *now + us; *now < end; *now += 10000) {
		size_t seen = s_sent.size();

		port->run(*now);
		for (size_t i = seen; i < s_sent.size(); i++)
			router_answers(s_sent[i]);
	}
}

int main()
{
	printf("test_eth_port\n");
	Sim::eth_tx = capture;

	EthPort port;
	/* start() reads the clock: run on from it */
	uint64_t now = Tdl::TimeStamp::now().get_us();
	uint16_t net;
	uint8_t node;

	/* Before start: nothing goes through */
	CHECK(!Sim::eth_rx(MAC_US, 6));

	port.start(MAC_US);
	CHECK(port.on());
	run(&port, &now, 50000);
	router_rtmp();
	run(&port, &now, 5 * S);
	net = port.aarp()->eth_addr(Aarp::Resolver::BOX).net();
	node = port.aarp()->eth_addr(Aarp::Resolver::BOX).node();
	CHECK(port.info()->state() == NetInfo::State_Ready && net == 1000 && node != 11);
	CHECK(port.info()->zone()[0] == 4 && port.info()->router());
	CHECK(port.stats()->bad == 0);
	printf("  start: 1000.%u in QNas, router 1000.11, %zu frames out\n", node,
	       s_sent.size());

	/* The router's tables, asked as the network became ready */
	run(&port, &now, S);
	CHECK(port.routes()->state() == Routes::State_Known && port.routes()->count() == 2);
	CHECK(port.routes()->cable_net() != 0);
	CHECK(port.zones()->state() == ZoneList::State_Known && port.zones()->count() == 2);
	CHECK(port.stats()->ddp == 4 && port.stats()->bad == 0);
	printf("  tables: 2 routes, the cable's network %u, 2 zones\n",
	       port.routes()->cable_net());

	/* A Mac asks for the box's address: the answer goes to it */
	s_sent.clear();
	deliver(Elap::BROADCAST, MAC_MAC, Elap_Aarp, [&](Skb *skb) {
		Aarp::put(skb, Aarp_Request, MAC_MAC, NodeAddr(1000, 9), ZERO, NodeAddr(net, node));
	});
	run(&port, &now, 10000);
	CHECK(s_sent.size() == 1);
	if (s_sent.size() == 1) {
		CHECK(!memcmp(s_sent[0].data(), MAC_MAC, 6));
		CHECK(s_sent[0][21] == 0xf3 && s_sent[0][22 + 7] == Aarp_Response);
	}
	CHECK(port.aarp()->resolve(NodeAddr(1000, 9)) &&
	      !memcmp(port.aarp()->resolve(NodeAddr(1000, 9)), MAC_MAC, 6));

	/* A DDP frame from a machine the box doesn't know: learnt */
	static const uint8_t echo[] = { 1, 'h', 'i' };
	SockAddr any = { { 0, NODE_BROADCAST }, Socket_Echo };
	SockAddr other = { { 1000, 30 }, Socket_Echo };
	ddp(MAC_OTHER, any, other, Ddp_Aep, echo, sizeof(echo));
	run(&port, &now, 10000);
	CHECK(port.aarp()->resolve(NodeAddr(1000, 30)) &&
	      !memcmp(port.aarp()->resolve(NodeAddr(1000, 30)), MAC_OTHER, 6));
	printf("  traffic: an AARP request answered, a DDP sender learnt\n");

	/* An Ethernet II frame, a bad checksum, and the box's own frame back */
	uint8_t e2[60] = {};
	memcpy(e2, MAC_US, 6);
	memcpy(e2 + 6, MAC_MAC, 6);
	e2[12] = 0x08;
	CHECK(Sim::eth_rx(e2, sizeof(e2)));
	deliver(Elap::BROADCAST, MAC_OTHER, Elap_Ddp, [&](Skb *skb) {
		memcpy(skb->put(sizeof(echo)), echo, sizeof(echo));
		Ddp::Long *h = Ddp::push_long(skb, any, other, Ddp_Aep);

		h->cksum = h->cksum ^ 1;
	});
	deliver(Elap::BROADCAST, MAC_US, Elap_Ddp, [&](Skb *skb) {
		memcpy(skb->put(sizeof(echo)), echo, sizeof(echo));
		Ddp::push_long(skb, any, other, Ddp_Aep);
	});
	unsigned int ddps = port.stats()->ddp;
	run(&port, &now, 10000);
	CHECK(port.stats()->bad == 2 && port.stats()->ddp == ddps);
	printf("  dropped: Ethernet II, a bad checksum; the box's own frame ignored\n");

	/* More frames than Skbs armed, all at once: the rest dropped, then all re-armed */
	unsigned int in = 0;
	for (unsigned int i = 0; i < EthPort::ARMED + 3; i++) {
		in += deliver(Elap::BROADCAST, MAC_OTHER, Elap_Ddp, [&](Skb *skb) {
			memcpy(skb->put(sizeof(echo)), echo, sizeof(echo));
			Ddp::push_long(skb, any, other, Ddp_Aep);
		});
	}
	CHECK(in == EthPort::ARMED);
	run(&port, &now, 10000);
	CHECK(port.stats()->ddp == ddps + EthPort::ARMED);
	CHECK(deliver(Elap::BROADCAST, MAC_OTHER, Elap_Ddp, [&](Skb *skb) {
		memcpy(skb->put(sizeof(echo)), echo, sizeof(echo));
		Ddp::push_long(skb, any, other, Ddp_Aep);
	}));
	printf("  burst: %u of %u in, the rest dropped, the Skbs back\n", in,
	       EthPort::ARMED + 3);

	/* Stop: nothing more goes through */
	port.stop();
	run(&port, &now, 10000);
	CHECK(!port.on() && port.info()->state() == NetInfo::State_Off);
	CHECK(!Sim::eth_rx(e2, sizeof(e2)));
	printf("  stop: closed\n");

	CHECK(s_pool.available() == 4);
	return test_result();
}
