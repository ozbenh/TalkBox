/*
 * The Wi-Fi network's information (At::NetInfo): the startup address, GetNetInfo and its
 * reply, the move into the network's range, RTMP Data, no router, a router heard late,
 * and the router's age.
 */
#include <cstdio>
#include <cstring>

#include "net/skb.h"
#include "net/appletalk/at.h"
#include "net/appletalk/elap.h"
#include "net/appletalk/ddp.h"
#include "net/appletalk/aarp.h"
#include "net/appletalk/rtmp.h"
#include "net/appletalk/zip.h"
#include "net/appletalk/netinfo.h"
#include "sim/at_eth_dev_sim.h"

#include "check.h"

using namespace At;

static const uint8_t MAC_US[6] = { 0x98, 0xfe, 0x54, 0x1a, 0x93, 0xff };
static const uint8_t MAC_ROUTER[6] = { 0xa8, 0xb8, 0xe0, 0x0a, 0xb0, 0x99 };
static const uint8_t MCAST[6] = { 0x09, 0x00, 0x07, 0x00, 0x00, 0x4c };
static const uint8_t QNAS[] = "\x04QNas";

static const uint64_t S = 1000000;

static SkbPool s_pool(8, 0);

/* The GetNetInfo requests the box sent, and the last one */
static unsigned int s_gnis;
static Ddp::Long s_gni;

static void capture(const Skb *skb)
{
	const uint8_t *f = skb->data();

	/* 802.3 + SNAP for DDP, a long header, ZIP GetNetInfo */
	if (f[21] == 0x9b && f[22 + 12] == Ddp_Zip && f[22 + 13] == Zip_GetNetInfo) {
		s_gnis++;
		memcpy(&s_gni, f + 22, sizeof(s_gni));
		CHECK(!memcmp(f, Elap::BROADCAST, 6) && f[22 + 13 + 6] == 0);
	}
}

struct Box {
	Aarp::Resolver	aarp;
	NetInfo		info;
	uint64_t	now;

	Box() : aarp(&s_pool), info(&s_pool, &aarp), now(5 * S)
	{
		s_gnis = 0;
		aarp.start(MAC_US);
		info.start(MAC_US, now);
	}

	/* Poll every 10 ms for us */
	void run(uint64_t us)
	{
		for (uint64_t end = now + us; now < end; now += 10000) {
			aarp.poll(now);
			info.poll(now);
		}
	}

	/* Hand the box a DDP packet from src, of len bytes of data */
	bool feed(const uint8_t src[6], const SockAddr &dst, const SockAddr &from, uint8_t type,
		  const uint8_t *data, unsigned int len)
	{
		Skb *skb = s_pool.alloc();

		skb->reset(HEADROOM);
		memcpy(skb->put(len), data, len);
		Ddp::push_long(skb, dst, from, type);
		CHECK(Ddp::check_long(skb));

		bool taken = info.input(src, skb, now);

		skb->free();
		return taken;
	}

	/* The router's RTMP Data: 1000.11, network 1000-1000 */
	void rtmp()
	{
		static const uint8_t d[] = { 0x03, 0xe8, 0x08, 0x0b,
					     0x03, 0xe8, 0x80, 0x03, 0xe8, 0x82 };
		SockAddr dst = { { 0, NODE_BROADCAST }, Socket_Rtmp };
		SockAddr src = { { 1000, 11 }, Socket_Rtmp };

		CHECK(feed(MAC_ROUTER, dst, src, Ddp_Rtmp, d, sizeof(d)));
	}

	/* A GetNetInfo Reply to dst, for the zone asked (a name), invalid or not */
	void gni_reply(const SockAddr &dst, const uint8_t *asked, bool invalid)
	{
		uint8_t d[64];
		Zip::GetNetInfo *g = (Zip::GetNetInfo *)d;
		unsigned int n = sizeof(*g);

		g->function = Zip_GetNetInfoReply;
		g->flags = invalid ? Zip::GNI_ZONE_INVALID : 0;
		g->start = 1000;
		g->end = 1000;
		memcpy(d + n, asked, 1 + asked[0]);
		n += 1 + asked[0];
		d[n++] = 6;
		memcpy(d + n, MCAST, 6);
		n += 6;
		if (invalid) {
			memcpy(d + n, QNAS, sizeof(QNAS) - 1);
			n += sizeof(QNAS) - 1;
		}

		SockAddr src = { { 1000, 11 }, Socket_Zip };

		CHECK(feed(MAC_ROUTER, dst, src, Ddp_Zip, d, n));
	}

	void own(uint16_t *net, uint8_t *node)
	{
		*net = aarp.eth_addr(Aarp::Resolver::BOX).net();
		*node = aarp.eth_addr(Aarp::Resolver::BOX).node();
	}
};

static void test_router()
{
	Box b;
	uint16_t net;
	uint8_t node;

	/* The startup address, then GetNetInfo from it */
	CHECK(b.info.state() == NetInfo::State_Probing);
	b.run(2 * S + 50000);
	CHECK(b.info.state() == NetInfo::State_Asking && s_gnis == 1);
	b.own(&net, &node);
	CHECK(net >= NetInfo::STARTUP_LO && net <= NetInfo::STARTUP_HI);
	CHECK(s_gni.snet == net && s_gni.snode == node && s_gni.dsock == Socket_Zip);
	CHECK(s_gni.dnet == 0 && s_gni.dnode == NODE_BROADCAST);
	printf("  startup: %u.%u held, then GetNetInfo broadcast\n", net, node);

	/* The router's broadcast reply: no zone asked, so QNas by default */
	SockAddr bcast = { { 0, NODE_BROADCAST }, Socket_Zip };
	b.gni_reply(bcast, (const uint8_t *)"", true);
	CHECK(b.info.state() == NetInfo::State_Moving);
	CHECK(b.info.lo() == 1000 && b.info.hi() == 1000);
	CHECK(!memcmp(b.info.zone(), QNAS, sizeof(QNAS) - 1));
	CHECK(b.info.router() && b.info.router_addr() == NodeAddr(1000, 11));
	CHECK(!memcmp(b.info.router_mac(), MAC_ROUTER, 6));
	b.run(2 * S + 50000);
	b.own(&net, &node);
	CHECK(b.info.state() == NetInfo::State_Ready && net == 1000 && node != 11);
	CHECK(b.aarp.resolve(NodeAddr(1000, 11)) &&
	      !memcmp(b.aarp.resolve(NodeAddr(1000, 11)), MAC_ROUTER, 6));

	/* Its RTMP Data, as before: nothing more to ask */
	b.rtmp();
	b.run(S);
	CHECK(b.info.state() == NetInfo::State_Ready && s_gnis == 1);
	printf("  router: zone QNas, range 1000-1000, the box at 1000.%u\n", node);

	/* Quiet for the router's age: gone, the rest stays */
	b.run(NetInfo::ROUTER_AGE_US + S);
	CHECK(!b.info.router() && b.info.state() == NetInfo::State_Ready);
	CHECK(b.info.lo() == 1000 && b.info.zone()[0] == 4);
	printf("  age: the router gone after %u s quiet\n",
	       (unsigned int)(NetInfo::ROUTER_AGE_US / S));
}

static void test_no_router()
{
	Box b;
	uint16_t net;
	uint8_t node;

	/* Every try, and a reply to someone else's request on the way */
	b.run(2 * S + 50000);
	SockAddr bcast = { { 0, NODE_BROADCAST }, Socket_Zip };
	b.gni_reply(bcast, (const uint8_t *)"\x05Other", false);
	CHECK(b.info.state() == NetInfo::State_Asking && !b.info.router());
	b.run(NetInfo::GNI_TRIES * NetInfo::GNI_EVERY_US + S);
	b.own(&net, &node);
	CHECK(s_gnis == NetInfo::GNI_TRIES && b.info.state() == NetInfo::State_Ready);
	CHECK(b.info.lo() == NetInfo::STARTUP_LO && b.info.zone()[0] == 0);
	CHECK(net >= NetInfo::STARTUP_LO);
	printf("  no router: %u GetNetInfos, then the startup range, no zone\n", s_gnis);

	/* A router heard late: ask again, a reply to the box itself, then the move */
	b.rtmp();
	CHECK(b.info.state() == NetInfo::State_Asking);
	b.run(50000);
	CHECK(s_gnis == NetInfo::GNI_TRIES + 1);
	SockAddr me = { { net, node }, Socket_Zip };
	b.gni_reply(me, (const uint8_t *)"", true);
	b.run(2 * S + 50000);
	b.own(&net, &node);
	CHECK(b.info.state() == NetInfo::State_Ready && net == 1000);
	CHECK(!memcmp(b.info.zone(), QNAS, sizeof(QNAS) - 1));
	printf("  late router: asked again, then 1000.%u in QNas\n", node);
}

static void test_silent_router()
{
	Box b;
	uint16_t net;
	uint8_t node;

	/* RTMP Data while probing, and no GetNetInfo Reply: the router's range, no zone */
	b.run(S);
	b.rtmp();
	b.run(S + 50000 + NetInfo::GNI_TRIES * NetInfo::GNI_EVERY_US + 50000);
	CHECK(b.info.state() == NetInfo::State_Moving && b.info.lo() == 1000);
	b.run(2 * S + 50000);
	b.own(&net, &node);
	CHECK(b.info.state() == NetInfo::State_Ready && net == 1000 && b.info.zone()[0] == 0);
	printf("  silent router: its RTMP range, 1000.%u, no zone\n", node);
}

int main()
{
	printf("test_netinfo\n");
	Sim::eth_tx = capture;
	test_router();
	test_no_router();
	test_silent_router();
	CHECK(s_pool.available() == 8);
	return test_result();
}
