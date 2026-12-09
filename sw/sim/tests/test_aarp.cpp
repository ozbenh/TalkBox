/*
 * The box's AARP (At::Aarp::Resolver): taking addresses by probing, trying another on a
 * conflict, answering requests and probes for what it holds, resolving with a request
 * for what it doesn't know, learning and gleaning, aging and a full table.
 */
#include <cstdio>
#include <cstring>
#include <vector>

#include "net/skb.h"
#include "net/appletalk/at.h"
#include "net/appletalk/elap.h"
#include "net/appletalk/aarp.h"
#include "net/appletalk/eth_dev.h"
#include "sim/at_eth_dev_sim.h"

#include "check.h"

using namespace At;

static const uint8_t MAC_US[6] = { 0x98, 0xfe, 0x54, 0x1a, 0x93, 0xff };
static const uint8_t MAC_MAC[6] = { 0x00, 0x05, 0x02, 0x11, 0x22, 0x33 };
static const uint8_t MAC_OTHER[6] = { 0x00, 0x05, 0x02, 0x44, 0x55, 0x66 };
static const uint8_t ZERO[6] = {};

static const uint64_t S = 1000000;

/* What the box sent: each frame's destination and AARP packet */
struct Sent {
	uint8_t		dst[6];
	Aarp::Packet	p;
};
static std::vector<Sent> s_sent;

static void capture(const Skb *skb)
{
	Sent s;

	CHECK(skb->len() == EthDev::FRAME_MIN);
	memcpy(s.dst, skb->data(), 6);
	memcpy(&s.p, skb->data() + sizeof(Elap::Header), sizeof(Aarp::Packet));
	s_sent.push_back(s);
}

static SkbPool s_pool(4, 0);

/* Hand r an AARP packet as if it arrived from sha */
static void feed(Aarp::Resolver *r, AarpFunction f, const uint8_t sha[6], uint16_t snet,
		 uint8_t snode, const uint8_t tha[6], uint16_t tnet, uint8_t tnode, uint64_t now)
{
	Skb *skb = s_pool.alloc();

	skb->reset(HEADROOM);
	Aarp::put(skb, f, sha, NodeAddr(snet, snode), tha, NodeAddr(tnet, tnode));
	r->input((const Aarp::Packet *)skb->data(), now);
	skb->free();
}

/* Poll r every 10 ms from *now for us */
static void run(Aarp::Resolver *r, uint64_t *now, uint64_t us)
{
	for (uint64_t end = *now + us; *now < end; *now += 10000)
		r->poll(*now);
}

static void test_claim(Aarp::Resolver *r, uint64_t *now)
{
	uint16_t net;
	uint8_t node;

	s_sent.clear();
	const unsigned int i = Aarp::Resolver::BOX;

	r->add_eth_addr(i, NodeAddr(1000, 37), *now);
	CHECK(r->eth_addr_state(i) == Aarp::Resolver::State_Probing);
	CHECK(r->eth_addr(i) == NodeAddr(1000, 37));
	run(r, now, 2 * S + 10000);
	CHECK(s_sent.size() == Aarp::Resolver::PROBES);
	for (const Sent &s : s_sent) {
		CHECK(!memcmp(s.dst, Elap::BROADCAST, 6) && s.p.function == Aarp_Probe);
		CHECK(s.p.spa.net == 1000 && s.p.spa.node == 37 && s.p.tpa.node == 37);
		CHECK(!memcmp(s.p.sha, MAC_US, 6));
	}
	CHECK(r->eth_addr_state(i) == Aarp::Resolver::State_Held);
	CHECK(r->find_eth_addr(NodeAddr(1000, 37)) == 0);
	printf("  claim: 10 probes for 1000.37, 200 ms apart, then held\n");

	/* A hint off the range: a random address in it */
	const unsigned int j = 1;

	r->add_eth_addr(j, NodeAddr(2000, 5), *now);
	net = r->eth_addr(j).net();
	node = r->eth_addr(j).node();
	CHECK(net == 1000 && node >= 1 && node <= 253 && node != 37);
	r->remove_eth_addr(j);

	/* A conflict while probing: someone answers for the address, so another */
	s_sent.clear();
	r->add_eth_addr(j, NodeAddr(1000, 40), *now);
	run(r, now, 300000);
	CHECK(s_sent.size() == 2);
	feed(r, Aarp_Response, MAC_OTHER, 1000, 40, MAC_US, 1000, 40, *now);
	node = r->eth_addr(j).node();
	CHECK(node != 40 && node != 37);
	s_sent.clear();
	run(r, now, 2 * S + 10000);
	CHECK(s_sent.size() == Aarp::Resolver::PROBES && s_sent[0].p.tpa.node == node);
	CHECK(r->find_eth_addr(NodeAddr(1000, node)) == (int)j);
	CHECK(r->find_eth_addr(NodeAddr(1000, 40)) < 0);
	printf("  conflict: an answer while probing 1000.40, then 1000.%u held\n", node);
}

static void test_answers(Aarp::Resolver *r, uint64_t now)
{
	/* A request for the box's address: a response to the asker, who it learns */
	s_sent.clear();
	feed(r, Aarp_Request, MAC_MAC, 1000, 9, ZERO, 1000, 37, now);
	CHECK(s_sent.size() == 1);
	const Aarp::Packet &a = s_sent[0].p;
	CHECK(!memcmp(s_sent[0].dst, MAC_MAC, 6) && a.function == Aarp_Response);
	CHECK(a.spa.net == 1000 && a.spa.node == 37 && !memcmp(a.sha, MAC_US, 6));
	CHECK(a.tpa.node == 9 && !memcmp(a.tha, MAC_MAC, 6));
	CHECK(r->resolve(NodeAddr(1000, 9)) &&
	      !memcmp(r->resolve(NodeAddr(1000, 9)), MAC_MAC, 6));

	/* A probe for it: the box defends it */
	s_sent.clear();
	feed(r, Aarp_Probe, MAC_OTHER, 1000, 37, ZERO, 1000, 37, now);
	CHECK(s_sent.size() == 1 && s_sent[0].p.function == Aarp_Response);
	CHECK(!memcmp(s_sent[0].dst, MAC_OTHER, 6) && s_sent[0].p.spa.node == 37);

	/* A request for someone else, and the box's own frames: no answer */
	s_sent.clear();
	feed(r, Aarp_Request, MAC_MAC, 1000, 9, ZERO, 1000, 99, now);
	feed(r, Aarp_Request, MAC_US, 1000, 37, ZERO, 1000, 37, now);
	CHECK(s_sent.empty());
	printf("  answers: a request and a probe for 1000.37 answered, others not\n");
}

static void test_resolve(Aarp::Resolver *r, uint64_t now)
{
	/* Unknown: nullptr, and a request from the box's own address */
	s_sent.clear();
	CHECK(!r->resolve(NodeAddr(1000, 50)));
	CHECK(s_sent.size() == 1 && s_sent[0].p.function == Aarp_Request);
	CHECK(!memcmp(s_sent[0].dst, Elap::BROADCAST, 6) && s_sent[0].p.spa.node == 37);
	CHECK(s_sent[0].p.tpa.net == 1000 && s_sent[0].p.tpa.node == 50);

	/* The response teaches it */
	feed(r, Aarp_Response, MAC_OTHER, 1000, 50, MAC_US, 1000, 37, now);
	CHECK(r->resolve(NodeAddr(1000, 50)) &&
	      !memcmp(r->resolve(NodeAddr(1000, 50)), MAC_OTHER, 6));

	/* The broadcast node needs no table */
	s_sent.clear();
	CHECK(r->resolve(NodeAddr(1000, NODE_BROADCAST)) == Elap::BROADCAST && s_sent.empty());

	/* Gleaning: a DDP frame from the range teaches, one from elsewhere doesn't, and it
	 * doesn't move an address the table knows elsewhere
	 */
	r->glean(NodeAddr(1000, 60), MAC_MAC, now);
	r->glean(NodeAddr(2000, 61), MAC_MAC, now);
	r->glean(NodeAddr(1000, 50), MAC_MAC, now);
	CHECK(r->resolve(NodeAddr(1000, 60)) &&
	      !memcmp(r->resolve(NodeAddr(1000, 60)), MAC_MAC, 6));
	s_sent.clear();
	CHECK(!r->resolve(NodeAddr(2000, 61)) && s_sent.size() == 1);
	CHECK(!memcmp(r->resolve(NodeAddr(1000, 50)), MAC_OTHER, 6));
	printf("  resolve: a request for the unknown, learnt from the answer and gleaned\n");
}

static void test_age_and_full(Aarp::Resolver *r, uint64_t *now)
{
	/* Keep 1000.9 heard, let the rest go quiet */
	unsigned int before = r->known();
	CHECK(before == 4);		/* 1000.40, which answered a probe, 9, 50 and 60 */
	*now += (Aarp::Resolver::AGE_S - 10) * S;
	r->glean(NodeAddr(1000, 9), MAC_MAC, *now);
	*now += 20 * S;
	r->poll(*now);
	CHECK(r->known() == 1);
	s_sent.clear();
	CHECK(r->resolve(NodeAddr(1000, 9)) && !r->resolve(NodeAddr(1000, 50)));
	printf("  age: %u entries, then 1 after %u s quiet\n", before, Aarp::Resolver::AGE_S);

	/* A full table makes room by dropping the one heard least recently: 1000.9 */
	for (unsigned int n = 100; r->known() < 60; n++) {
		*now += S;
		r->glean(NodeAddr(1000, (uint8_t)n), MAC_MAC, *now);
	}
	unsigned int full = r->known();
	*now += S;
	r->glean(NodeAddr(1000, 250), MAC_MAC, *now);
	CHECK(r->known() == full);
	s_sent.clear();
	CHECK(!r->resolve(NodeAddr(1000, 9)) && r->resolve(NodeAddr(1000, 250)));
	printf("  full: %u entries; a new one replaces the oldest\n", full);
}

/* Another machine on an address the box holds, which the probes missed */
static void test_duplicate(Aarp::Resolver *r, uint64_t *now)
{
	uint16_t net, was_net;
	uint8_t node, was_node;

	was_net = r->eth_addr(0).net();
	was_node = r->eth_addr(0).node();

	/* A probe for it is defended, and keeps it */
	s_sent.clear();
	feed(r, Aarp_Probe, MAC_OTHER, was_net, was_node, ZERO, was_net, was_node, *now);
	CHECK(s_sent.size() == 1 && r->find_eth_addr(NodeAddr(was_net, was_node)) == 0);

	/* A request from it: the box takes another */
	feed(r, Aarp_Request, MAC_OTHER, was_net, was_node, ZERO, 1000, 9, *now);
	CHECK(r->eth_addr_state(0) == Aarp::Resolver::State_Probing);
	net = r->eth_addr(0).net();
	node = r->eth_addr(0).node();
	CHECK(net == 1000 && node != was_node);
	CHECK(r->find_eth_addr(NodeAddr(was_net, was_node)) < 0);
	CHECK(r->resolve(NodeAddr(1000, was_node)) &&
	      !memcmp(r->resolve(NodeAddr(1000, was_node)), MAC_OTHER, 6));
	run(r, now, 2 * S + 10000);
	CHECK(r->find_eth_addr(NodeAddr(net, node)) == 0);
	printf("  duplicate: an AARP request from 1000.%u, now 1000.%u\n", was_node, node);

	/* A DDP frame from it, from the box's own Ethernet address: nothing */
	r->glean(NodeAddr(net, node), MAC_US, *now);
	CHECK(r->find_eth_addr(NodeAddr(net, node)) == 0);

	/* From another one: another address again */
	was_node = node;
	r->glean(NodeAddr(net, node), MAC_MAC, *now);
	net = r->eth_addr(0).net();
	node = r->eth_addr(0).node();
	CHECK(node != was_node && r->resolve(NodeAddr(1000, was_node)) &&
	      !memcmp(r->resolve(NodeAddr(1000, was_node)), MAC_MAC, 6));
	run(r, now, 2 * S + 10000);
	CHECK(r->find_eth_addr(NodeAddr(net, node)) == 0);
	printf("  duplicate: a DDP frame from 1000.%u, now 1000.%u\n", was_node, node);
}

int main()
{
	printf("test_aarp\n");
	Sim::eth_tx = capture;

	Aarp::Resolver r(&s_pool);
	uint64_t now = 5 * S;

	r.start(MAC_US);
	r.set_range(1000, 1000);
	test_claim(&r, &now);
	test_answers(&r, now);
	test_resolve(&r, now);
	test_age_and_full(&r, &now);
	test_duplicate(&r, &now);
	CHECK(s_pool.available() == 4);
	return test_result();
}
