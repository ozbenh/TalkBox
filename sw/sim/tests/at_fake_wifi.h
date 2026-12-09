#ifndef __AT_FAKE_WIFI_H
#define __AT_FAKE_WIFI_H

/*
 * The Wi-Fi side for the tests of the cable's router and the NAT: the box's Resolver,
 * NetInfo, Routes and ZoneList, on a clock of their own, with the frames they send
 * captured, and a fake router that answers them.
 */
#include <cstring>
#include <vector>

#include "net/appletalk/at.h"
#include "net/appletalk/elap.h"
#include "net/appletalk/ddp.h"
#include "net/appletalk/atp.h"
#include "net/appletalk/aarp.h"
#include "net/appletalk/rtmp.h"
#include "net/appletalk/zip.h"
#include "net/appletalk/netinfo.h"
#include "net/appletalk/routes.h"
#include "net/appletalk/zones.h"
#include "sim/at_eth_dev_sim.h"

using namespace At;

static const uint8_t MAC_US[6] = { 0x98, 0xfe, 0x54, 0x1a, 0x93, 0xff };
static const uint8_t MAC_ROUTER[6] = { 0xa8, 0xb8, 0xe0, 0x0a, 0xb0, 0x99 };

static const uint64_t S = 1000000;

static SkbPool s_wifi_pool(8, 0);
static std::vector<std::vector<uint8_t>> s_eth_sent;

/* Sim::eth_tx: keep every frame the box sends */
static void capture(const Skb *skb)
{
	s_eth_sent.emplace_back(skb->data(), skb->data() + skb->len());
}

/* The Wi-Fi side, on a clock of its own, and its router, 1000.11, when there is one:
 * GetNetInfo in zone QNas, two routes, and the zones QNas and Lab
 */
struct Wifi {
	Aarp::Resolver	aarp;
	NetInfo		info;
	Routes		routes;
	ZoneList	zones;
	uint64_t	now;
	bool		ready;
	bool		router;

	Wifi(bool router)
		: aarp(&s_wifi_pool), info(&s_wifi_pool, &aarp),
		  routes(&s_wifi_pool, &aarp, &info), zones(&s_wifi_pool, &aarp, &info),
		  now(5 * S), ready(false), router(router)
	{
		aarp.start(MAC_US);
		info.start(MAC_US, now);
		routes.start(MAC_US);
		zones.start(MAC_US);
	}

	/* Poll every 10 ms until the routes and the zones are known */
	void run()
	{
		for (uint64_t end = now + 20 * S; now < end; now += 10000) {
			s_eth_sent.clear();
			aarp.poll(now);
			info.poll(now);
			if (info.state() == NetInfo::State_Ready && !ready) {
				routes.ask(now);
				zones.ask(now);
			}
			ready = info.state() == NetInfo::State_Ready;
			routes.poll(now);
			zones.poll(now);

			std::vector<std::vector<uint8_t>> sent;

			sent.swap(s_eth_sent);
			for (const std::vector<uint8_t> &f : sent)
				if (router && f[21] == 0x9b)
					answer((const Ddp::Long *)(f.data() + 22));
			if (routes.state() == Routes::State_Known &&
			    zones.state() == ZoneList::State_Known)
				return;
		}
	}

	template <typename F>
	void feed(const SockAddr &dst, const SockAddr &src, uint8_t type, F fill)
	{
		Skb *skb = s_wifi_pool.alloc();

		skb->reset(HEADROOM);
		fill(skb);
		Ddp::push_long(skb, dst, src, type);
		info.input(MAC_ROUTER, skb, now);
		routes.input(skb, now);
		zones.input(skb, now);
		skb->free();
	}

	template <size_t N>
	void feed(const SockAddr &dst, const SockAddr &src, uint8_t type, const uint8_t (&d)[N])
	{
		feed(dst, src, type, [&](Skb *skb) { memcpy(skb->put(N), d, N); });
	}

	void answer(const Ddp::Long *h)
	{
		const uint8_t *d = (const uint8_t *)(h + 1);
		SockAddr to = { { h->snet, h->snode }, h->ssock };
		SockAddr zip = { { 1000, 11 }, Socket_Zip };
		SockAddr rtmp = { { 1000, 11 }, Socket_Rtmp };

		if (h->type == Ddp_Zip && d[0] == Zip_GetNetInfo) {
			static const uint8_t r[] = {
				Zip_GetNetInfoReply, Zip::GNI_ZONE_INVALID, 0x03, 0xe8, 0x03, 0xf1,
				0, 6, 0x09, 0x00, 0x07, 0x00, 0x00, 0x4c, 4, 'Q', 'N', 'a', 's',
			};
			SockAddr bcast = { { 0, NODE_BROADCAST }, Socket_Zip };

			feed(bcast, zip, Ddp_Zip, r);
		} else if (h->type == Ddp_RtmpRequest) {
			static const uint8_t r[] = { 0x03, 0xe8, 0x08, 0x0b, 0x03, 0xe8, 0x80,
						     0x03, 0xf1, 0x82, 0x07, 0xd0, 0x81, 0x07,
						     0xd5, 0x82 };

			feed(to, rtmp, Ddp_Rtmp, r);
		} else if (h->type == Ddp_Atp && h->dsock == Socket_Zip) {
			const Atp::Header *a = (const Atp::Header *)d;
			static const uint8_t names[] = { 4, 'Q', 'N', 'a', 's', 3, 'L', 'a', 'b' };
			static const uint8_t user[4] = { 1, 0, 0, 2 };

			feed(to, zip, Ddp_Atp, [&](Skb *skb) {
				memcpy(skb->put(sizeof(names)), names, sizeof(names));
				Atp::push(skb, Atp::TRESP | Atp::EOM, 0, a->tid, user);
			});
		}
	}

	/* RTMP Data from the router, broadcast, with a route over net */
	void route_over(uint16_t net)
	{
		uint8_t d[] = { 0x03, 0xe8, 0x08, 0x0b, 0x03, 0xe8, 0x80, 0x03, 0xf1, 0x82,
				(uint8_t)(net >> 8), (uint8_t)net, 0x02 };
		SockAddr bcast = { { 0, NODE_BROADCAST }, Socket_Rtmp };
		SockAddr rtmp = { { 1000, 11 }, Socket_Rtmp };

		feed(bcast, rtmp, Ddp_Rtmp, d);
	}
};

#endif /* __AT_FAKE_WIFI_H */
