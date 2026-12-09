/*
 * AppleTalk's packets (net/appletalk/): frames built layer by layer and read back, the
 * length checks (padding counted in the 802.3 length, truncated frames), DDP's checksum,
 * and the readers of RTMP tuples and NBP tuples.
 */
#include <cstdio>
#include <cstring>

#include "net/skb.h"
#include "net/appletalk/at.h"
#include "net/appletalk/elap.h"
#include "net/appletalk/aarp.h"
#include "net/appletalk/ddp.h"
#include "net/appletalk/rtmp.h"
#include "net/appletalk/zip.h"
#include "net/appletalk/nbp.h"
#include "net/appletalk/atp.h"

#include "check.h"

using namespace At;

static const uint8_t MAC_US[6] = { 0x98, 0xfe, 0x54, 0x1a, 0x93, 0xff };
static const uint8_t MAC_ROUTER[6] = { 0xa8, 0xb8, 0xe0, 0x0a, 0xb0, 0x99 };

static SkbPool s_pool(8, 0);

static Skb *new_skb()
{
	Skb *skb = s_pool.alloc();

	skb->reset(HEADROOM);
	return skb;
}

/* Copy bytes into a new Skb, at offset 0, as the Wi-Fi device receives a frame */
static Skb *received(const uint8_t *f, unsigned int len)
{
	Skb *skb = s_pool.alloc();

	skb->reset(0);
	memcpy(skb->put(len), f, len);
	return skb;
}

/* DDP's checksum as netatalk writes it, to check ours against */
static uint16_t ref_checksum(const uint8_t *p, unsigned int len)
{
	uint16_t sum = 0;

	for (unsigned int i = 0; i < len; i++) {
		sum += p[i];
		if (sum & 0x8000)
			sum = sum << 1 | 1;
		else
			sum <<= 1;
	}
	return sum ? sum : 0xffff;
}

static void test_checksum()
{
	uint8_t buf[13 + 64] = {};
	Ddp::Long *h = (Ddp::Long *)buf;

	/* All zeros sum to 0, which goes out as 0xffff */
	CHECK(Ddp::checksum(h, 14) == 0xffff);
	/* After nine zero bytes: 1, rotated, is 2; then + 2 is 4, rotated, 8 */
	buf[13] = 1;
	CHECK(Ddp::checksum(h, 14) == 2);
	buf[14] = 2;
	CHECK(Ddp::checksum(h, 15) == 8);

	/* The rotation's carry, on bytes that set the top bit */
	for (unsigned int i = 0; i < sizeof(buf); i++)
		buf[i] = (uint8_t)(i * 37 + 11);
	CHECK(Ddp::checksum(h, sizeof(buf)) == ref_checksum(buf + 4, sizeof(buf) - 4));
	printf("  checksum: known sums, 0 as 0xffff, the carry against netatalk's\n");
}

/* An NBP lookup, built from the inside out, and read back the way the receiver does */
static void test_build_and_read()
{
	static const uint8_t OBJ[] = "\x01=", TYPE[] = "\x09" "AFPServer", ZONE[] = "\x04QNas";
	Skb *skb = new_skb();

	Nbp::Header *nh = Nbp::put_header(skb, Nbp_LkUp, 42);
	SockAddr me = { { 65353, 112 }, 253 };
	CHECK(Nbp::put_tuple(skb, nh, me, 0, OBJ, TYPE, ZONE));
	CHECK(nh->function() == Nbp_LkUp && nh->count() == 1);

	SockAddr all = { { 0, NODE_BROADCAST }, Socket_Nbp };
	Ddp::Long *dh = Ddp::push_long(skb, all, me, Ddp_Nbp);
	unsigned int ddp_len = skb->len();
	CHECK(dh->length() == ddp_len && dh->hops() == 0 && dh->cksum);
	Elap::push(skb, Elap::BROADCAST, MAC_US, Elap_Ddp);
	CHECK(skb->headroom() == HEADROOM - 22 - 13);

	/* The bytes on the wire */
	const uint8_t *f = skb->data();
	CHECK(!memcmp(f, Elap::BROADCAST, 6) && !memcmp(f + 6, MAC_US, 6));
	CHECK((unsigned int)(f[12] << 8 | f[13]) == 8 + ddp_len);
	CHECK(!memcmp(f + 14, "\xaa\xaa\x03\x08\x00\x07\x80\x9b", 8));
	CHECK((unsigned int)(f[22] << 8 | f[23]) == ddp_len && f[26] == 0 && f[27] == 0);
	CHECK((f[28] << 8 | f[29]) == 65353 && f[31] == 112 && f[33] == 253 && f[34] == Ddp_Nbp);

	/* Read back, as from Wi-Fi */
	Skb *rx = received(skb->data(), skb->len());
	CHECK(Elap::check(rx) == Elap_Ddp);
	rx->pull(sizeof(Elap::Header));
	Ddp::Long *rh = Ddp::check_long(rx);
	CHECK(rh && rh->snet == 65353 && rh->snode == 112 && rh->type == Ddp_Nbp);
	rx->pull(sizeof(Ddp::Long));

	const Nbp::Header *rn = (const Nbp::Header *)rx->data();
	CHECK(rn->function() == Nbp_LkUp && rn->count() == 1 && rn->id == 42);
	Nbp::Tuple t;
	uint8_t *end = rx->data() + rx->len();
	uint8_t *next = Nbp::next_tuple(rx->data() + sizeof(Nbp::Header), end, &t);
	CHECK(next == end && t.head->net == 65353 && t.head->node == 112);
	CHECK(t.head->socket == 253 && !memcmp(t.type, TYPE, sizeof(TYPE) - 1));
	CHECK(!memcmp(t.zone, ZONE, sizeof(ZONE) - 1));

	/* The NAT's rewrite in place, then the checksum again */
	t.head->net = 1000;
	t.head->node = 37;
	CHECK(rh->cksum != Ddp::checksum(rh, rh->length()));
	Ddp::update_checksum(rh);
	rx->push(sizeof(Ddp::Long));
	CHECK(Ddp::check_long(rx) == rh);

	skb->free();
	rx->free();
	printf("  build and read: NBP in DDP in 802.3, %u bytes; a rewrite in place\n",
	       ddp_len + 22);
}

/* The router's RTMP Data as the board saw it: 16 bytes of data, and an 802.3 length that
 * counts the padding up to 60 bytes
 */
static void test_router_rtmp()
{
	static const uint8_t data[16] = {
		0x03, 0xe8, 0x08, 0x0b,				/* 1000, 8 bits, node 11 */
		0x03, 0xe8, 0x80, 0x03, 0xe8, 0x82,		/* 1000-1000, 0 hops */
		0x07, 0xd0, 0x81, 0x07, 0xd1, 0x82,		/* 2000-2001, 1 hop */
	};
	Skb *skb = new_skb();
	memcpy(skb->put(sizeof(data)), data, sizeof(data));
	SockAddr bcast = { { 0, NODE_BROADCAST }, Socket_Rtmp };
	SockAddr router = { { 1000, 11 }, Socket_Rtmp };
	Ddp::push_long(skb, bcast, router, Ddp_Rtmp)->cksum = 0;
	Elap::push(skb, Elap::BROADCAST, MAC_ROUTER, Elap_Ddp);

	/* Pad to 60, and count the padding in the 802.3 length, as the router does */
	uint8_t f[60] = {};
	memcpy(f, skb->data(), skb->len());
	f[12] = 0;
	f[13] = 46;
	skb->free();

	Skb *rx = received(f, sizeof(f));
	CHECK(Elap::check(rx) == Elap_Ddp && rx->len() == 60);
	rx->pull(sizeof(Elap::Header));
	Ddp::Long *h = Ddp::check_long(rx);
	CHECK(h && rx->len() == 13 + 16);
	rx->pull(sizeof(Ddp::Long));

	const Rtmp::Header *rh = (const Rtmp::Header *)rx->data();
	CHECK(rh->net == 1000 && rh->id_len == 8 && rh->id == 11);

	const uint8_t *p = rx->data() + sizeof(Rtmp::Header), *end = rx->data() + rx->len();
	Rtmp::Route r[3];
	unsigned int n = 0;
	while (n < 3 && (p = Rtmp::next_route(p, end, &r[n])))
		n++;
	CHECK(n == 2);
	CHECK(r[0].extended && r[0].start == 1000 && r[0].end == 1000 && r[0].distance == 0);
	CHECK(r[1].extended && r[1].start == 2000 && r[1].end == 2001 && r[1].distance == 1);
	rx->free();
	printf("  router's RTMP: padding in the 802.3 length, cut at DDP's; 2 routes\n");
}

static void test_bad_lengths()
{
	uint8_t f[80] = {};
	Skb *skb;

	/* A good DDP frame of 13 + 10 bytes, with no checksum */
	SockAddr a = { { 1000, 5 }, 200 };
	SockAddr b = { { 1000, 6 }, 201 };
	skb = new_skb();
	memset(skb->put(10), 0x5a, 10);
	Ddp::push_long(skb, a, b, Ddp_Atp)->cksum = 0;
	Elap::push(skb, MAC_ROUTER, MAC_US, Elap_Ddp);
	unsigned int len = skb->len();
	memcpy(f, skb->data(), len);
	skb->free();

	/* Truncated: the 802.3 length runs past what arrived */
	skb = received(f, len - 1);
	CHECK(Elap::check(skb) == Elap_None);
	skb->free();

	/* An Ethernet II type, and another SNAP */
	f[12] = 0x80;
	skb = received(f, len);
	CHECK(Elap::check(skb) == Elap_None);
	skb->free();
	f[12] = 0;
	f[21] = 0x9c;
	skb = received(f, len);
	CHECK(Elap::check(skb) == Elap_None);
	skb->free();
	f[21] = 0x9b;

	/* DDP's length over what arrived, under the header, then the hop count ignored */
	f[22] = 0;
	f[23] = 24;
	skb = received(f, len);
	CHECK(Elap::check(skb) == Elap_Ddp);
	skb->pull(22);
	CHECK(!Ddp::check_long(skb));
	skb->free();
	f[23] = 12;
	skb = received(f, len);
	Elap::check(skb);
	skb->pull(22);
	CHECK(!Ddp::check_long(skb));
	skb->free();
	f[22] = 3 << 2;		/* 3 hops */
	f[23] = 23;
	skb = received(f, len);
	Elap::check(skb);
	skb->pull(22);
	Ddp::Long *h = Ddp::check_long(skb);
	CHECK(h && h->hops() == 3 && h->length() == 23);
	skb->free();

	/* A checksum that doesn't match */
	f[22] = 0;
	f[24] = 0x12;
	skb = received(f, len);
	Elap::check(skb);
	skb->pull(22);
	CHECK(!Ddp::check_long(skb));
	skb->free();
	f[24] = 0;

	/* More than 586 bytes of data */
	uint8_t big[22 + 13 + 587] = {};
	memcpy(big, f, 22 + 13);
	big[12] = (8 + 13 + 587) >> 8;
	big[13] = (uint8_t)(8 + 13 + 587);
	big[22] = (13 + 587) >> 8;
	big[23] = (uint8_t)(13 + 587);
	skb = received(big, sizeof(big));
	CHECK(Elap::check(skb) == Elap_Ddp);
	skb->pull(22);
	CHECK(!Ddp::check_long(skb));
	skb->free();

	/* A short header: its length, too */
	static const uint8_t s[] = { 0x00, 0x07, 0xfd, 0xfe, 0x03, 0xaa, 0xbb, 0xcc };
	skb = received(s, sizeof(s));
	Ddp::Short *sh = Ddp::check_short(skb);
	CHECK(sh && sh->dsock == 0xfd && sh->type == Ddp_Atp && skb->len() == 7);
	skb->free();
	skb = received(s, 6);
	CHECK(!Ddp::check_short(skb));
	skb->free();
	printf("  bad lengths: truncated, not AppleTalk, DDP's length, checksum, too long\n");
}

static void test_aarp()
{
	static const uint8_t zero[6] = {};
	Skb *skb = new_skb();

	Aarp::put(skb, Aarp_Probe, MAC_US, NodeAddr(65353, 112), zero, NodeAddr(65353, 112));
	Elap::push(skb, Elap::BROADCAST, MAC_US, Elap_Aarp);
	CHECK(skb->len() == 22 + 28);
	CHECK(!memcmp(skb->data() + 14, "\xaa\xaa\x03\x00\x00\x00\x80\xf3", 8));

	Skb *rx = received(skb->data(), skb->len());
	CHECK(Elap::check(rx) == Elap_Aarp);
	rx->pull(sizeof(Elap::Header));
	const Aarp::Packet *p = Aarp::check(rx);
	CHECK(p && p->function == Aarp_Probe && !memcmp(p->sha, MAC_US, 6));
	CHECK(p->spa.net == 65353 && p->spa.node == 112 && p->tpa.node == 112);
	rx->data()[1] = 6;		/* not Ethernet */
	CHECK(!Aarp::check(rx));
	skb->free();
	rx->free();
	printf("  AARP: a probe built and read back\n");
}

static void test_nbp_limits()
{
	static const uint8_t A[] = "\x01" "a";
	uint8_t name33[34];
	Skb *skb = new_skb();
	SockAddr me = { { 1, 2 }, 3 };

	memset(name33, 'x', sizeof(name33));
	name33[0] = 33;
	Nbp::Header *h = Nbp::put_header(skb, Nbp_LkUpReply, 1);
	CHECK(!Nbp::put_tuple(skb, h, me, 0, name33, A, A));
	for (unsigned int i = 0; i < Nbp::COUNT_MAX; i++)
		CHECK(Nbp::put_tuple(skb, h, me, i, A, A, A));
	CHECK(!Nbp::put_tuple(skb, h, me, 15, A, A, A) && h->count() == 15);

	/* Each tuple read, then a tuple cut short */
	uint8_t *p = skb->data() + sizeof(Nbp::Header), *end = skb->data() + skb->len();
	Nbp::Tuple t;
	unsigned int n = 0;
	while (p < end && (p = Nbp::next_tuple(p, end, &t)))
		n++;
	CHECK(n == 15 && t.head->enumerator == 14);
	CHECK(!Nbp::next_tuple(skb->data() + sizeof(Nbp::Header), skb->data() + 2 + 5 + 4,
			       &t));

	/* A name longer than NAME_MAX in a received tuple */
	p = skb->data() + sizeof(Nbp::Header) + sizeof(Nbp::TupleHead);
	p[0] = 40;
	CHECK(!Nbp::next_tuple(skb->data() + sizeof(Nbp::Header), end, &t));
	skb->free();

	/* RTMP: the nonextended marker, then a tuple, then an extended one cut short */
	static const uint8_t rt[] = { 0x00, 0x00, 0x82, 0x00, 0x2a, 0x02, 0x03, 0xe8, 0x80, 0x03 };
	Rtmp::Route r;
	const uint8_t *q = Rtmp::next_route(rt, rt + sizeof(rt), &r);
	CHECK(q == rt + 6 && !r.extended && r.start == 42 && r.end == 42 && r.distance == 2);
	CHECK(!Rtmp::next_route(q, rt + sizeof(rt), &r));
	printf("  limits: NBP's 15 tuples and 32-character names, tuples cut short\n");
}

/* ZIP's zone list query over ATP, the deepest stack the box builds */
static void test_atp_zip()
{
	Skb *skb = new_skb();
	Zip::AtpUser u = { Zip_GetZoneList, 0, 1 };

	Atp::push(skb, Atp::TREQ, 1, 0x1234, (const uint8_t *)&u);
	SockAddr router = { { 1000, 11 }, Socket_Zip };
	SockAddr me = { { 65353, 112 }, 250 };
	Ddp::push_long(skb, router, me, Ddp_Atp);
	Elap::push(skb, MAC_ROUTER, MAC_US, Elap_Ddp);
	CHECK(skb->headroom() == HEADROOM - 22 - 13 - 8);

	Skb *rx = received(skb->data(), skb->len());
	CHECK(Elap::check(rx) == Elap_Ddp);
	rx->pull(sizeof(Elap::Header));
	CHECK(Ddp::check_long(rx));
	rx->pull(sizeof(Ddp::Long));
	const Atp::Header *a = Atp::check(rx);
	CHECK(a && (a->ctl & Atp::FUNCTION_MASK) == Atp::TREQ && a->seq == 1 && a->tid == 0x1234);
	const Zip::AtpUser *ru = (const Zip::AtpUser *)a->user;
	CHECK(ru->function == Zip_GetZoneList && ru->index == 1);
	skb->free();
	rx->free();
	printf("  ATP: a ZIP GetZoneList in ATP in DDP in 802.3, in HEADROOM\n");
}

int main()
{
	printf("test_at_packet\n");
	test_checksum();
	test_build_and_read();
	test_router_rtmp();
	test_bad_lengths();
	test_aarp();
	test_nbp_limits();
	test_atp_zip();
	CHECK(s_pool.available() == 8);
	return test_result();
}
