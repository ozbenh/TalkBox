/*
 * The routes and the zones on Wi-Fi (At::Routes, At::ZoneList): the Route Data Request
 * and its answer, the cable's network number and a route that takes it, a router that
 * ignores the request, no router; the zone list over ATP, in two responses, with
 * retries, cut to fit.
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
#include "net/appletalk/rtmp.h"
#include "net/appletalk/zip.h"
#include "net/appletalk/netinfo.h"
#include "net/appletalk/routes.h"
#include "net/appletalk/zones.h"
#include "sim/at_eth_dev_sim.h"

#include "check.h"

using namespace At;

static const uint8_t MAC_US[6] = { 0x98, 0xfe, 0x54, 0x1a, 0x93, 0xff };
static const uint8_t MAC_ROUTER[6] = { 0xa8, 0xb8, 0xe0, 0x0a, 0xb0, 0x99 };

static const uint64_t S = 1000000;

static SkbPool s_pool(8, 0);

/* The frames the box sent, from the DDP header on, with the Ethernet destination */
struct Sent {
	uint8_t			dst[6];
	std::vector<uint8_t>	ddp;
};
static std::vector<Sent> s_sent;

static void capture(const Skb *skb)
{
	const uint8_t *f = skb->data();

	if (f[21] != 0x9b)
		return;

	Sent s;
	const Ddp::Long *h = (const Ddp::Long *)(f + 22);

	memcpy(s.dst, f, 6);
	s.ddp.assign(f + 22, f + 22 + h->length());
	s_sent.push_back(s);
}

/* Count the frames sent of DDP type, and return the last one's header */
static unsigned int sent(uint8_t type, const Sent **last = nullptr)
{
	unsigned int n = 0;

	for (const Sent &s : s_sent) {
		if (s.ddp[12] == type) {
			n++;
			if (last)
				*last = &s;
		}
	}
	return n;
}

struct Box {
	Aarp::Resolver	aarp;
	NetInfo		info;
	Routes		routes;
	ZoneList	zones;
	uint64_t	now;
	bool		ready;
	bool		answer_gni;

	Box(bool router)
		: aarp(&s_pool), info(&s_pool, &aarp), routes(&s_pool, &aarp, &info),
		  zones(&s_pool, &aarp, &info), now(5 * S), ready(false), answer_gni(router)
	{
		s_sent.clear();
		aarp.start(MAC_US);
		info.start(MAC_US, now);
		routes.start(MAC_US);
		zones.start(MAC_US);
	}

	/* Poll every 10 ms for us, as EthPort does, with the router answering GetNetInfo */
	void run(uint64_t us)
	{
		for (uint64_t end = now + us; now < end; now += 10000) {
			size_t seen = s_sent.size();

			aarp.poll(now);
			info.poll(now);
			if (info.state() == NetInfo::State_Ready && !ready) {
				routes.ask(now);
				zones.ask(now);
			}
			ready = info.state() == NetInfo::State_Ready;
			routes.poll(now);
			zones.poll(now);
			for (size_t i = seen; i < s_sent.size(); i++)
				if (answer_gni && s_sent[i].ddp[12] == Ddp_Zip &&
				    s_sent[i].ddp[13] == Zip_GetNetInfo)
					gni_reply();
		}
	}

	/* Hand the box a DDP packet from the router, built by fill() */
	template <typename F>
	void feed(const SockAddr &dst, const SockAddr &src, uint8_t type, F fill)
	{
		Skb *skb = s_pool.alloc();

		skb->reset(HEADROOM);
		fill(skb);
		Ddp::push_long(skb, dst, src, type);
		CHECK(Ddp::check_long(skb));
		info.input(MAC_ROUTER, skb, now);
		routes.input(skb, now);
		zones.input(skb, now);
		skb->free();
	}

	void gni_reply()
	{
		static const uint8_t d[] = {
			Zip_GetNetInfoReply, Zip::GNI_ZONE_INVALID, 0x03, 0xe8, 0x03, 0xf1,
			0, 6, 0x09, 0x00, 0x07, 0x00, 0x00, 0x4c, 4, 'Q', 'N', 'a', 's',
		};
		SockAddr dst = { { 0, NODE_BROADCAST }, Socket_Zip };
		SockAddr src = { { 1000, 11 }, Socket_Zip };

		feed(dst, src, Ddp_Zip, [&](Skb *skb) { memcpy(skb->put(sizeof(d)), d, sizeof(d)); });
	}

	SockAddr me(uint8_t socket)
	{
		SockAddr a;

		a.socket = socket;
		a.addr = aarp.eth_addr(Aarp::Resolver::BOX);
		return a;
	}

	/* RTMP Data from the router, to dst, with the tuples given as start, end,
	 * distance (start == end and distance under 0x80: a nonextended tuple)
	 */
	void rtmp(const SockAddr &dst, std::vector<Rtmp::Route> routes)
	{
		SockAddr src = { { 1000, 11 }, Socket_Rtmp };

		feed(dst, src, Ddp_Rtmp, [&](Skb *skb) {
			Rtmp::Header *h = (Rtmp::Header *)skb->put(sizeof(Rtmp::Header));

			h->net = 1000;
			h->id_len = 8;
			h->id = 11;
			for (const Rtmp::Route &r : routes) {
				if (!r.extended) {
					Rtmp::Tuple *t = (Rtmp::Tuple *)skb->put(sizeof(*t));

					t->net = r.start;
					t->distance = r.distance;
					continue;
				}

				Rtmp::ExtTuple *x = (Rtmp::ExtTuple *)skb->put(sizeof(*x));

				x->start = r.start;
				x->distance = r.distance | Rtmp::EXTENDED;
				x->end = r.end;
				x->version = Rtmp::VERSION;
			}
		});
	}

	/* A zone list response to the transaction tid: last or not, with names */
	void zone_reply(uint16_t tid, bool last, std::vector<const char *> names)
	{
		SockAddr src = { { 1000, 11 }, Socket_Zip };

		feed(me(ZoneList::SOCKET), src, Ddp_Atp, [&](Skb *skb) {
			for (const char *n : names) {
				size_t len = strlen(n);
				uint8_t *p = skb->put(1 + len);

				p[0] = len;
				memcpy(p + 1, n, len);
			}

			Zip::AtpUser u;

			u.function = last;
			u.zero = 0;
			u.index = names.size();
			Atp::push(skb, Atp::TRESP | Atp::EOM, 0, tid, (const uint8_t *)&u);
		});
	}
};

/* Return whether net lies in a route of r's, or next to one */
static bool near_route(const Routes &r, uint16_t net)
{
	for (unsigned int i = 0; i < r.count(); i++)
		if (net + 1 >= r.route(i)->start && net <= r.route(i)->end + 1)
			return true;
	return false;
}

static void test_rdr()
{
	Box b(true);

	/* Ready in 1000-1009: the request goes to the router, unicast */
	b.run(5 * S);
	CHECK(b.info.state() == NetInfo::State_Ready && b.info.lo() == 1000 && b.info.hi() == 1009);
	CHECK(b.routes.state() == Routes::State_Asking && b.routes.cable_net() == 0);

	const Sent *rdr = nullptr;

	CHECK(sent(Ddp_RtmpRequest, &rdr) >= 1);
	if (rdr) {
		const Ddp::Long *h = (const Ddp::Long *)rdr->ddp.data();

		CHECK(!memcmp(rdr->dst, MAC_ROUTER, 6) && h->dnet == 1000 && h->dnode == 11);
		CHECK(h->dsock == Socket_Rtmp && h->ssock == Socket_Rtmp);
		CHECK(rdr->ddp.size() == 14 && rdr->ddp[13] == Rtmp_RdrNoSplit);
	}

	/* The answer, in two packets: known once the line stays quiet */
	SockAddr me = b.me(Socket_Rtmp);
	b.rtmp(me, { { 1000, 1009, 0, true }, { 2000, 2005, 1, true }, { 42, 42, 2, false } });
	b.run(100000);
	b.rtmp(me, { { 1000, 1009, 0, true }, { 3000, 3000, 2, true } });
	CHECK(b.routes.state() == Routes::State_Asking);
	b.run(Routes::QUIET_US + 20000);
	CHECK(b.routes.state() == Routes::State_Known && b.routes.count() == 4);

	uint16_t cable = b.routes.cable_net();

	CHECK(cable >= 1 && cable <= Routes::NET_TOP && !near_route(b.routes, cable));
	printf("  rdr: %u routes in two packets, the cable's network %u\n", b.routes.count(),
	       cable);

	/* A route that holds the number, broadcast later: another one */
	SockAddr bcast = { { 0, NODE_BROADCAST }, Socket_Rtmp };
	b.rtmp(bcast, { { 1000, 1009, 0, true }, { cable, (uint16_t)(cable + 3), 1, true } });
	CHECK(b.routes.count() == 5 && b.routes.cable_net() != cable);
	CHECK(!near_route(b.routes, b.routes.cable_net()));
	printf("  taken: %u in a new route, now %u\n", cable, b.routes.cable_net());

	/* Half the numbers in one route: the pick still lands outside */
	cable = b.routes.cable_net();
	b.rtmp(bcast, { { 1, 0x7f00, 3, true }, { cable, cable, 2, false } });
	CHECK(b.routes.cable_net() > 0x7f01 && !near_route(b.routes, b.routes.cable_net()));
}

static void test_rdr_ignored()
{
	Box b(true);

	/* Nothing answers: the request again, RDR_TRIES times, then the GetNetInfo range */
	b.run(5 * S);
	b.run(Routes::RDR_TRIES * Routes::RDR_EVERY_US + S);
	CHECK(sent(Ddp_RtmpRequest) == Routes::RDR_TRIES);
	CHECK(b.routes.state() == Routes::State_Known && b.routes.count() == 1);
	CHECK(b.routes.route(0)->start == 1000 && b.routes.route(0)->end == 1009);
	CHECK(!near_route(b.routes, b.routes.cable_net()));
	printf("  ignored: %u requests, then the network's range alone\n", Routes::RDR_TRIES);

	/* The 10 s broadcast instead of an answer */
	Box c(true);
	SockAddr bcast = { { 0, NODE_BROADCAST }, Socket_Rtmp };

	c.run(5 * S + 2 * Routes::RDR_EVERY_US);
	CHECK(c.routes.state() == Routes::State_Asking);
	c.rtmp(bcast, { { 1000, 1009, 0, true }, { 2000, 2005, 1, true } });
	c.run(Routes::QUIET_US + 20000);
	CHECK(c.routes.state() == Routes::State_Known && c.routes.count() == 2);
	printf("  broadcast: its Data counts as the answer\n");
}

static void test_no_router()
{
	Box b(false);

	b.run(NetInfo::GNI_TRIES * NetInfo::GNI_EVERY_US + 4 * S);
	CHECK(b.info.state() == NetInfo::State_Ready && !b.info.router());
	CHECK(b.routes.state() == Routes::State_Known && b.routes.count() == 0);
	CHECK(b.routes.cable_net() >= 1 && b.routes.cable_net() <= Routes::NET_TOP);
	CHECK(sent(Ddp_RtmpRequest) == 0);
	CHECK(b.zones.state() == ZoneList::State_Known && b.zones.count() == 0);
	CHECK(sent(Ddp_Atp) == 0);
	printf("  no router: no request, the cable's network %u, no zones\n",
	       b.routes.cable_net());
}

/* Return the user bytes of the last zone list request, and its TID */
static Zip::AtpUser last_zone_request(uint16_t *tid)
{
	const Sent *s = nullptr;
	Zip::AtpUser u = {};

	sent(Ddp_Atp, &s);
	CHECK(s != nullptr);
	if (s) {
		const Ddp::Long *h = (const Ddp::Long *)s->ddp.data();
		const Atp::Header *a = (const Atp::Header *)(h + 1);

		CHECK(!memcmp(s->dst, MAC_ROUTER, 6) && h->dsock == Socket_Zip);
		CHECK(h->ssock == ZoneList::SOCKET && a->ctl == Atp::TREQ && a->seq == 1);
		memcpy(&u, a->user, 4);
		*tid = a->tid;
	}
	return u;
}

static void test_zones()
{
	Box b(true);
	uint16_t tid, tid2;

	/* The first request, from index 1 */
	b.run(5 * S);
	CHECK(b.zones.state() == ZoneList::State_Asking && sent(Ddp_Atp) == 1);
	Zip::AtpUser u = last_zone_request(&tid);
	CHECK(u.function == Zip_GetZoneList && u.index == 1);

	/* Another transaction's response: ignored */
	b.zone_reply(tid + 1, true, { "Nope" });
	CHECK(b.zones.state() == ZoneList::State_Asking && b.zones.count() == 0);

	/* Two zones, not the last: then a request from index 3 */
	b.zone_reply(tid, false, { "QNas", "Lab" });
	b.run(20000);
	u = last_zone_request(&tid2);
	CHECK(sent(Ddp_Atp) == 2 && u.index == 3 && tid2 != tid);

	/* Lost: the same request again a second later */
	b.run(ZoneList::EVERY_US);
	CHECK(sent(Ddp_Atp) == 3);
	u = last_zone_request(&tid);
	CHECK(tid == tid2 && u.index == 3);
	b.zone_reply(tid, true, { "Office" });
	CHECK(b.zones.state() == ZoneList::State_Known && b.zones.count() == 3);
	CHECK(b.zones.bytes() == 5 + 4 + 7 && !memcmp(b.zones.names(), "\x04QNas\x03Lab\x06Office", 16));
	printf("  zones: 3 in two responses, one request lost\n");

	/* A router that never answers: TRIES requests, then nothing */
	Box c(true);

	c.run(5 * S + ZoneList::TRIES * ZoneList::EVERY_US + S);
	CHECK(sent(Ddp_Atp) == ZoneList::TRIES && c.zones.state() == ZoneList::State_Known);
	CHECK(c.zones.count() == 0);
	printf("  silent: %u requests, then no zones\n", ZoneList::TRIES);

	/* More than BYTES: cut at the last name that fits */
	Box d(true);
	static const char *const LONG = "0123456789abcdef0123456789abcdef";
	std::vector<const char *> many(17, LONG);

	d.run(5 * S);
	last_zone_request(&tid);
	d.zone_reply(tid, false, many);
	CHECK(d.zones.state() == ZoneList::State_Known);
	CHECK(d.zones.count() == ZoneList::BYTES / 33 && d.zones.bytes() <= ZoneList::BYTES);
	printf("  cut: %u of 17 long names kept\n", d.zones.count());
}

int main()
{
	printf("test_routes\n");
	Sim::eth_tx = capture;
	test_rdr();
	test_rdr_ignored();
	test_no_router();
	test_zones();
	CHECK(s_pool.available() == 8);
	return test_result();
}
