/*
 * The NAT (At::Nat), between the LocalTalk bench (lt_bench.h) with the scripted Mac
 * (lt_mac.h) and the fake Wi-Fi side (at_fake_wifi.h), with the box as the cable's
 * router (At::CablePort):
 *
 * - The Mac's first packet makes its slot, and the Resolver probes for its Ethernet
 *   address, the box's network and the Mac's node ID. Until it holds it, the Mac's
 *   packets for Ethernet are dropped.
 * - From the cable: the source becomes the slot's Ethernet address, the hop count goes
 *   up, the checksum is right again; to the machine's hardware address on the range, to
 *   the router beyond it, dropped with an AARP request for an unknown machine.
 * - From Ethernet: the destination becomes the Mac's cable address, in an LLAP frame
 *   with the long header.
 * - The Mac's packet for its own Ethernet address comes back to it on the cable.
 * - A packet at the most hops is dropped.
 * - Lookups: the Mac's lookup request goes to the router from its Ethernet address,
 *   zone "*" made the network's; a lookup broadcast on Ethernet goes on the cable; the
 *   Mac's answer carries its Ethernet address. Without a router, the Mac's request
 *   goes out as a lookup broadcast on Ethernet, for zone "*".
 * - The server info filter, on from the start: the answer to the Mac's ASP GetStatus
 *   keeps only its AppleTalk address and the versions up to AFP 2.1, the rest of the
 *   info in its place. With the filter off, the answer crosses as it is.
 * - With every slot in use, a new node gets none.
 * - stop() gives the Ethernet addresses up.
 */
#include "lt_bench.h"
#include "lt_mac.h"
#include "net/appletalk/cable_port.h"
#include "net/appletalk/nat.h"
#include "net/appletalk/nbp.h"
#include "net/appletalk/atp.h"
#include "net/appletalk/afp.h"
#include "at_fake_wifi.h"

#include "check.h"

/* The scripted Mac's node ID, and a file server's address on Ethernet */
static const uint8_t MAC_NODE = 5;
static const uint8_t MAC_SERVER[6] = { 0x00, 0x11, 0x32, 0x0a, 0x0b, 0x0c };
static const NodeAddr SERVER(1000, 20);

static uint16_t be16(const uint8_t *p)
{
	return p[0] << 8 | p[1];
}

/* A datagram of type with a long header, from src.ssock to dst.dsock, with a checksum,
 * and hops hops
 */
static std::vector<uint8_t> ddp_long(NodeAddr dst, uint8_t dsock, NodeAddr src, uint8_t ssock,
				     uint8_t type, const std::vector<uint8_t> &data,
				     unsigned int hops = 0)
{
	unsigned int len = 13 + data.size();
	std::vector<uint8_t> d = { (uint8_t)(len >> 8), (uint8_t)len, 0, 0,
				   (uint8_t)(dst.net() >> 8), (uint8_t)dst.net(),
				   (uint8_t)(src.net() >> 8), (uint8_t)src.net(),
				   dst.node(), src.node(), dsock, ssock, type };

	d.insert(d.end(), data.begin(), data.end());

	uint16_t sum = Ddp::checksum((const Ddp::Long *)d.data(), d.size());

	d[0] |= hops << 2;
	d[2] = sum >> 8;
	d[3] = sum;
	return d;
}

/* An ATP datagram of 4 bytes, from src.ssock to dst.dsock */
static std::vector<uint8_t> datagram(NodeAddr dst, uint8_t dsock, NodeAddr src, uint8_t ssock,
				     unsigned int hops = 0)
{
	return ddp_long(dst, dsock, src, ssock, Ddp_Atp, { 0xde, 0xad, 0xbe, 0xef }, hops);
}

/* ATP data: ctl, seq, tid, the first user byte, then data */
static std::vector<uint8_t> atp(uint8_t ctl, uint8_t seq, uint16_t tid, uint8_t user0,
				const std::vector<uint8_t> &data = {})
{
	std::vector<uint8_t> d = { ctl, seq, (uint8_t)(tid >> 8), (uint8_t)tid, user0, 0, 0, 0 };

	d.insert(d.end(), data.begin(), data.end());
	return d;
}

/* A file server's info, as an AFP 2.2 server sends it: the name "QNas", a signature, an
 * address list (an IP address, the server's AppleTalk address, an IP address and port),
 * a UTF-8 name after the list, and the versions (2.0, 2.1, 2.2, 3.1) last
 */
static const unsigned int INFO_LIST = 40;
static const unsigned int INFO_UTF8 = INFO_LIST + 1 + 6 + 6 + 8;
static const unsigned int INFO_VERSIONS = INFO_UTF8 + 6;
static const char VERSIONS[] = "\x04\x0e" "AFPVersion 2.0" "\x0e" "AFPVersion 2.1"
			       "\x06" "AFP2.2" "\x06" "AFP3.1";

static std::vector<uint8_t> server_info()
{
	std::vector<uint8_t> d(INFO_UTF8, 0);
	static const uint8_t name[] = { 4, 'Q', 'N', 'a', 's' };
	static const uint8_t list[] = { 3, 6, 1, 192, 168, 1, 10,
					 6, 3, 0x03, 0xe8, 20, 0x81,
					 8, 2, 192, 168, 1, 10, 0x02, 0x24 };

	d[2] = 0;			/* the versions' offset */
	d[3] = INFO_VERSIONS;
	d[8] = 0x02;			/* flags: UTF-8 name, TCP, signature */
	d[9] = 0x30;
	memcpy(&d[10], name, sizeof(name));
	d[16] = 0;			/* the signature's offset, at the even offset 16 */
	d[17] = 22;
	d[18] = 0;			/* the list's */
	d[19] = INFO_LIST;
	d[20] = 0;			/* the UTF-8 name's */
	d[21] = INFO_UTF8;
	memcpy(&d[INFO_LIST], list, sizeof(list));
	d.insert(d.end(), { 0, 4, 'Q', 'N', 'a', 's' });
	d.insert(d.end(), VERSIONS, VERSIONS + sizeof(VERSIONS) - 1);
	return d;
}

/* NBP data: function and id, then one tuple, addr.sock and the name object:type@zone */
static std::vector<uint8_t> nbp(NbpFunction function, uint8_t id, NodeAddr addr, uint8_t sock,
				const char *object, const char *type, const char *zone)
{
	std::vector<uint8_t> d = { (uint8_t)(function << 4 | 1), id,
				   (uint8_t)(addr.net() >> 8), (uint8_t)addr.net(), addr.node(),
				   sock, 0 };

	for (const char *str : { object, type, zone }) {
		d.push_back(strlen(str));
		d.insert(d.end(), str, str + strlen(str));
	}
	return d;
}

/* The Mac's packet with a short header, from its NBP socket to the box's */
static std::vector<uint8_t> mac_nbp(uint8_t box, const std::vector<uint8_t> &data)
{
	unsigned int len = 5 + data.size();
	std::vector<uint8_t> p = { box, MAC_NODE, Lt::Llap_DdpShort, (uint8_t)(len >> 8),
				   (uint8_t)len, Socket_Nbp, Socket_Nbp, Ddp_Nbp };

	p.insert(p.end(), data.begin(), data.end());
	return p;
}

/* The NBP tuple's name in d, from its first name on, as "object:type@zone" */
static std::string tuple_name(const uint8_t *d)
{
	std::string s;

	for (const char *sep : { ":", "@", "" }) {
		s += std::string((const char *)d + 1, d[0]) + sep;
		d += 1 + d[0];
	}
	return s;
}

/* The Mac's packet: LLAP to the box's node, then the datagram */
static std::vector<uint8_t> from_mac(uint8_t box, const std::vector<uint8_t> &d)
{
	std::vector<uint8_t> p = { box, MAC_NODE, Lt::Llap_DdpLong };

	p.insert(p.end(), d.begin(), d.end());
	return p;
}

/* Return whether the datagram at d, of len bytes, has a checksum that matches */
static bool checksum_ok(const uint8_t *d, size_t len)
{
	return be16(d + 2) == Ddp::checksum((const Ddp::Long *)d, len);
}

/* Hand nat the datagram d as if it came from Ethernet, and return whether it took it */
static bool from_eth(Nat *nat, const std::vector<uint8_t> &d)
{
	Skb *skb = s_wifi_pool.alloc();

	skb->reset(HEADROOM);
	memcpy(skb->put(d.size()), d.data(), d.size());
	if (!Ddp::check_long(skb))
		return false;
	if (nat->from_eth(skb))
		return true;
	skb->free();
	return false;
}

/* The DDP frames the box sent on Ethernet, from s_eth_sent */
static std::vector<std::vector<uint8_t>> eth_ddp()
{
	std::vector<std::vector<uint8_t>> out;

	for (const std::vector<uint8_t> &f : s_eth_sent)
		if (f.size() > 22 + 13 && f[21] == 0x9b)
			out.push_back(f);
	return out;
}

/* The AARP requests the box sent, for node */
static unsigned int aarp_requests(uint8_t node)
{
	unsigned int n = 0;

	for (const std::vector<uint8_t> &f : s_eth_sent)
		if (f.size() >= 22 + 28 && f[21] == 0xf3 && f[22 + 7] == Aarp_Request &&
		    f[22 + 27] == node)
			n++;
	return n;
}

int main()
{
	printf("test_nat\n");
	Tdl::Core::boot();
	Sim::eth_tx = capture;

	LtBench w(SimChip::RP2350);
	Mac mac(&w, false, MAC_NODE);
	Wifi wifi(true);
	CablePort port(&w.engine, &wifi.info, &wifi.routes, &wifi.zones);
	Nat nat(&w.engine, &wifi.aarp, &wifi.info, &wifi.routes, &port);

	port.set_nat(&nat);
	w.own_rx = false;
	w.engine.set_cable(Lt::Engine::Cable_Straight);
	w.run_for(Sim::ms(1));

	/* The Wi-Fi side's clock goes on from where wifi.run() left it */
	Wifi *wp = &wifi;
	CablePort *cp = &port;
	Nat *np = &nat;
	uint64_t base = 0;
	auto now = [&]() { return base + w.sim.now() / Sim::us(1); };
	auto until = [&](auto done, unsigned int ms) {
		return w.run_until([&]() {
			uint64_t t = now();

			wp->aarp.poll(t);
			cp->run(t);
			np->run(t);
			return done();
		}, Sim::ms(ms));
	};
	auto wait = [&](unsigned int ms) { until([&]() { return false; }, ms); };

	port.start();
	nat.start(MAC_US);
	CHECK(until([&]() { return w.engine.node() != 0; }, 3000));
	wifi.run();
	base = wifi.now;
	CHECK(until([&]() { return port.routing(); }, 100));

	uint8_t box = w.engine.node();
	uint16_t cable = wifi.routes.cable_net();
	NodeAddr box_eth = wifi.aarp.eth_addr(Aarp::Resolver::BOX);
	NodeAddr mac_cable(cable, MAC_NODE);

	/* The first packet: a slot, its address probing; the packet itself is dropped */
	s_eth_sent.clear();
	mac.send(from_mac(box, datagram(SERVER, 0x80, mac_cable, 0xfd)));
	CHECK(until([&]() { return nat.slot(0)->cable_addr.value() != 0; }, 100));
	CHECK(nat.slot(0)->cable_addr == mac_cable && !nat.slot(0)->eth_addr.value());
	CHECK(wifi.aarp.eth_addr_state(1) == Aarp::Resolver::State_Probing);
	CHECK(wifi.aarp.eth_addr(1) == NodeAddr(box_eth.net(), MAC_NODE));
	CHECK(nat.stats()->probing == 1 && eth_ddp().empty());
	CHECK(until([&]() { return nat.slot(0)->eth_addr.value() != 0; }, 2500));

	NodeAddr mac_eth = nat.slot(0)->eth_addr;

	CHECK(mac_eth == NodeAddr(box_eth.net(), MAC_NODE));
	printf("  slot: cable node %u is %u.%u, after the probes\n", MAC_NODE, mac_eth.net(),
	       mac_eth.node());

	/* To a server on the range, which the AARP cache knows */
	wifi.aarp.glean(SERVER, MAC_SERVER, now());
	s_eth_sent.clear();
	mac.send(from_mac(box, datagram(SERVER, 0x80, mac_cable, 0xfd)));
	CHECK(until([&]() { return !eth_ddp().empty(); }, 100));
	{
		std::vector<uint8_t> f = eth_ddp()[0];
		const uint8_t *d = f.data() + 22;

		CHECK(!memcmp(f.data(), MAC_SERVER, 6) && !memcmp(f.data() + 6, MAC_US, 6));
		CHECK((d[0] >> 2 & 0xf) == 1 && (be16(d) & 0x3ff) == 17);
		CHECK(be16(d + 4) == SERVER.net() && d[8] == SERVER.node() && d[10] == 0x80);
		CHECK(be16(d + 6) == mac_eth.net() && d[9] == mac_eth.node() && d[11] == 0xfd);
		CHECK(checksum_ok(d, 17) && !memcmp(d + 13, "\xde\xad\xbe\xef", 4));
	}
	printf("  to Ethernet: from %u.%u, one hop, the checksum again\n", mac_eth.net(),
	       mac_eth.node());

	/* To an unknown machine on the range: dropped, and an AARP request */
	s_eth_sent.clear();
	mac.send(from_mac(box, datagram(NodeAddr(1000, 21), 0x80, mac_cable, 0xfd)));
	CHECK(until([&]() { return nat.stats()->no_aarp == 1; }, 100));
	CHECK(eth_ddp().empty() && aarp_requests(21) == 1);
	printf("  unknown: dropped, an AARP request for 1000.21\n");

	/* Beyond the range: to the router */
	s_eth_sent.clear();
	mac.send(from_mac(box, datagram(NodeAddr(2000, 7), 0x80, mac_cable, 0xfd)));
	CHECK(until([&]() { return !eth_ddp().empty(); }, 100));
	CHECK(!memcmp(eth_ddp()[0].data(), MAC_ROUTER, 6));
	CHECK(nat.stats()->to_eth == 2);
	printf("  beyond the range: to the router\n");

	/* From Ethernet: to the Mac, at its cable address */
	mac.got.clear();
	CHECK(from_eth(&nat, datagram(mac_eth, 0xfd, SERVER, 0x80, 2)));
	CHECK(until([&]() { return !mac.got.empty(); }, 100));
	{
		const std::vector<uint8_t> &p = mac.got[0];
		const uint8_t *d = p.data() + 3;

		CHECK(p.size() == 3 + 17 && p[0] == MAC_NODE && p[1] == box);
		CHECK(p[2] == Lt::Llap_DdpLong && (d[0] >> 2 & 0xf) == 3);
		CHECK(be16(d + 4) == cable && d[8] == MAC_NODE && d[10] == 0xfd);
		CHECK(be16(d + 6) == SERVER.net() && d[9] == SERVER.node() && d[11] == 0x80);
		CHECK(checksum_ok(d, 17));
	}
	CHECK(nat.stats()->to_cable == 1);
	printf("  to the cable: to %u.%u, in a long header\n", cable, MAC_NODE);

	/* Not for a slot: left to the caller */
	CHECK(!from_eth(&nat, datagram(NodeAddr(1000, 99), 0xfd, SERVER, 0x80)));

	/* For its own Ethernet address: back to the Mac, from it */
	mac.got.clear();
	mac.send(from_mac(box, datagram(mac_eth, 0x80, mac_cable, 0xfd)));
	CHECK(until([&]() { return !mac.got.empty(); }, 100));
	{
		const uint8_t *d = mac.got[0].data() + 3;

		CHECK(mac.got[0][2] == Lt::Llap_DdpLong);
		CHECK(be16(d + 4) == cable && d[8] == MAC_NODE);
		CHECK(be16(d + 6) == mac_eth.net() && d[9] == mac_eth.node());
		CHECK(checksum_ok(d, 17));
	}
	CHECK(nat.stats()->turned == 1);
	printf("  turned back: to its own Ethernet address\n");

	/* At the most hops: dropped */
	s_eth_sent.clear();
	mac.send(from_mac(box, datagram(SERVER, 0x80, mac_cable, 0xfd, Ddp::HOPS_MAX)));
	CHECK(until([&]() { return nat.stats()->hops == 1; }, 100));
	CHECK(eth_ddp().empty());
	printf("  hops: dropped at %u\n", Ddp::HOPS_MAX);

	/* The server info, answering the Mac's ASP GetStatus: as it is with the test off,
	 * only the AppleTalk address in its list with it on
	 */
	{
		std::vector<uint8_t> info = server_info();

		CHECK(nat.info_filter());
		for (bool on : { false, true }) {
			uint16_t tid = 0x1234 + on;
			uint32_t to_eth = nat.stats()->to_eth;

			nat.set_info_filter(on);
			mac.send(from_mac(box, ddp_long(SERVER, 0x81, mac_cable, 0xfa, Ddp_Atp,
							atp(Atp::TREQ, 1, tid, Asp_GetStatus))));
			CHECK(until([&]() { return nat.stats()->to_eth == to_eth + 1; }, 100));
			mac.got.clear();
			CHECK(from_eth(&nat, ddp_long(mac_eth, 0xfa, SERVER, 0x81, Ddp_Atp,
						      atp(Atp::TRESP | Atp::EOM, 0, tid, 0, info))));
			CHECK(until([&]() { return !mac.got.empty(); }, 100));

			const std::vector<uint8_t> &p = mac.got[0];
			const uint8_t *d = p.data() + 3;
			const uint8_t *got = d + 13 + 8;

			CHECK(p.size() == 3 + 13 + 8 + info.size() && checksum_ok(d, p.size() - 3));
			if (!on) {
				CHECK(!memcmp(got, info.data(), info.size()));
				continue;
			}
			CHECK(!memcmp(got, info.data(), INFO_LIST));
			CHECK(got[INFO_LIST] == 1 &&
			      !memcmp(got + INFO_LIST + 1, "\x06\x03\x03\xe8\x14\x81", 6));
			CHECK(!memcmp(got + INFO_UTF8, info.data() + INFO_UTF8, 6));
			CHECK(!memcmp(got + INFO_VERSIONS,
				      "\x02\x0e" "AFPVersion 2.0" "\x0e" "AFPVersion 2.1", 1 + 15 + 15));
		}
		nat.set_info_filter(true);

		/* The filter alone: no list without the TCP flag, a list that doesn't fit */
		std::vector<uint8_t> d = server_info();

		d[9] &= ~0x20;
		CHECK(Afp::remove_ip_addrs(d.data(), d.data() + d.size()) == 0);
		d = server_info();
		d[INFO_LIST + 1 + 6] = 40;

		std::vector<uint8_t> before = d;

		CHECK(Afp::remove_ip_addrs(d.data(), d.data() + d.size()) == 0 && d == before);
		d = server_info();
		CHECK(Afp::remove_ip_addrs(d.data(), d.data() + d.size()) == 2);

		/* The versions after 2.1: two removed, none the second time; a list that
		 * doesn't fit
		 */
		CHECK(Afp::trim_versions(d.data(), d.data() + d.size()) == 2);
		CHECK(Afp::trim_versions(d.data(), d.data() + d.size()) == 0);
		d = server_info();
		d[INFO_VERSIONS] = 5;
		before = d;
		CHECK(Afp::trim_versions(d.data(), d.data() + d.size()) == 0 && d == before);
	}
	printf("  server info filter: on from the start, its AppleTalk address and versions up "
	       "to 2.1 only; off, as it is\n");

	/* The Mac's lookup request: to the router, from its Ethernet address, zone "*"
	 * made the network's
	 */
	s_eth_sent.clear();
	mac.send(mac_nbp(box, nbp(Nbp_BrRq, 7, mac_cable, 0xfd, "=", "AFPServer", "*")));
	CHECK(until([&]() { return !eth_ddp().empty(); }, 100));
	{
		std::vector<uint8_t> f = eth_ddp()[0];
		const uint8_t *d = f.data() + 22;
		unsigned int len = be16(d) & 0x3ff;

		CHECK(!memcmp(f.data(), MAC_ROUTER, 6));
		CHECK(be16(d + 4) == 1000 && d[8] == 11 && d[10] == Socket_Nbp);
		CHECK(be16(d + 6) == mac_eth.net() && d[9] == mac_eth.node());
		CHECK(d[11] == Socket_Nbp);
		CHECK(d[12] == Ddp_Nbp && d[13] == (Nbp_BrRq << 4 | 1) && d[14] == 7);
		CHECK(be16(d + 15) == mac_eth.net() && d[17] == mac_eth.node());
		CHECK(d[18] == 0xfd);
		CHECK(tuple_name(d + 20) == "=:AFPServer@QNas");
		CHECK(len == 13 + 2 + 5 + 2 + 10 + 5 && f.size() >= 22 + len);
		CHECK(checksum_ok(d, len));
	}
	CHECK(nat.stats()->lookups_to_eth == 1);
	printf("  lookup: to the router, from %u.%u, '=:AFPServer@QNas'\n", mac_eth.net(),
	       mac_eth.node());

	/* A lookup broadcast on Ethernet: on the cable, broadcast */
	NodeAddr asker(1000, 30);
	mac.got.clear();
	std::vector<uint8_t> lkup = nbp(Nbp_LkUp, 9, asker, 0xfc, "=", "AFPServer", "QNas");

	CHECK(from_eth(&nat, ddp_long(NodeAddr(0, NODE_BROADCAST), Socket_Nbp,
				      NodeAddr(1000, 11), Socket_Nbp, Ddp_Nbp, lkup)));
	CHECK(until([&]() { return !mac.got.empty(); }, 100));
	{
		const std::vector<uint8_t> &p = mac.got[0];
		const uint8_t *d = p.data() + 3;

		CHECK(p[0] == NODE_BROADCAST && p[1] == box && p[2] == Lt::Llap_DdpLong);
		CHECK(be16(d + 4) == cable && d[8] == NODE_BROADCAST && d[10] == Socket_Nbp);
		CHECK(be16(d + 6) == 1000 && d[9] == 11 && (d[0] >> 2 & 0xf) == 1);
		CHECK(d[13] == (Nbp_LkUp << 4 | 1) && be16(d + 15) == 1000 && d[17] == 30);
		CHECK(checksum_ok(d, p.size() - 3));
	}
	CHECK(nat.stats()->lookups_to_cable == 1);

	/* The Mac's answer: its name at its Ethernet address, as it is on the cable and on
	 * network 0
	 */
	wifi.aarp.glean(asker, MAC_SERVER, now());
	for (uint16_t net : { cable, (uint16_t)0 }) {
		s_eth_sent.clear();
		std::vector<uint8_t> reply = nbp(Nbp_LkUpReply, 9, NodeAddr(net, MAC_NODE),
						 0xfa, "Mac", "AFPServer", "*");

		mac.send(from_mac(box, ddp_long(asker, 0xfc, mac_cable, Socket_Nbp, Ddp_Nbp,
						reply)));
		CHECK(until([&]() { return !eth_ddp().empty(); }, 100));

		std::vector<uint8_t> f = eth_ddp()[0];
		const uint8_t *d = f.data() + 22;

		CHECK(be16(d + 4) == 1000 && d[8] == 30);
		CHECK(be16(d + 15) == mac_eth.net() && d[17] == mac_eth.node());
		CHECK(d[18] == 0xfa);
		CHECK(tuple_name(d + 20) == "Mac:AFPServer@*");
		CHECK(checksum_ok(d, be16(d) & 0x3ff));
	}
	printf("  lookup from Ethernet: on the cable; the answer at %u.%u\n", mac_eth.net(),
	       mac_eth.node());

	/* Three more nodes fill the slots; a fifth gets none */
	for (uint8_t node = 6; node <= 9; node++) {
		std::vector<uint8_t> p = { 255, node, Lt::Llap_DdpLong };
		std::vector<uint8_t> d = datagram(SERVER, 0x80, NodeAddr(cable, node), 0xfd);

		p.insert(p.end(), d.begin(), d.end());
		mac.tx.send(w.sim.now(), p.data(), p.size());
		wait(20);
	}
	CHECK(nat.slot(Nat::SLOTS - 1)->cable_addr == NodeAddr(cable, 8));
	CHECK(nat.stats()->no_slot == 1 && nat.stats()->probing == 4);
	printf("  full: %u slots, node 9 gets none\n", Nat::SLOTS);

	/* stop(): the Ethernet addresses given up */
	nat.stop();
	CHECK(wifi.aarp.eth_addr_state(1) == Aarp::Resolver::State_Free);
	CHECK(wifi.aarp.find_eth_addr(mac_eth) < 0);
	CHECK(wifi.aarp.eth_addr_state(Aarp::Resolver::BOX) == Aarp::Resolver::State_Held);
	printf("  stop: the slots' addresses given up, the box's kept\n");

	/* Without a router: a lookup broadcast on Ethernet, for zone "*" */
	port.stop();
	Wifi alone(false);
	alone.run();
	CablePort port2(&w.engine, &alone.info, &alone.routes, &alone.zones);
	Nat nat2(&w.engine, &alone.aarp, &alone.info, &alone.routes, &port2);

	port2.set_nat(&nat2);
	wp = &alone;
	cp = &port2;
	np = &nat2;
	base = alone.now - w.sim.now() / Sim::us(1);
	port2.start();
	nat2.start(MAC_US);
	wait(5);
	CHECK(until([&]() { return port2.routing(); }, 3000));
	cable = alone.routes.cable_net();
	mac_cable = NodeAddr(cable, MAC_NODE);
	mac.send(from_mac(box, datagram(SERVER, 0x80, mac_cable, 0xfd)));
	CHECK(until([&]() { return nat2.slot(0)->eth_addr.value() != 0; }, 2500));
	mac_eth = nat2.slot(0)->eth_addr;
	s_eth_sent.clear();
	mac.send(mac_nbp(box, nbp(Nbp_BrRq, 8, mac_cable, 0xfd, "=", "AFPServer", "TalkBox")));
	CHECK(until([&]() { return !eth_ddp().empty(); }, 100));
	{
		std::vector<uint8_t> f = eth_ddp()[0];
		const uint8_t *d = f.data() + 22;

		CHECK(!memcmp(f.data(), Elap::BROADCAST, 6));
		CHECK(be16(d + 4) == 0 && d[8] == NODE_BROADCAST && d[10] == Socket_Nbp);
		CHECK(be16(d + 6) == mac_eth.net() && d[9] == mac_eth.node());
		CHECK(d[13] == (Nbp_LkUp << 4 | 1) && d[14] == 8);
		CHECK(be16(d + 15) == mac_eth.net() && d[17] == mac_eth.node());
		CHECK(tuple_name(d + 20) == "=:AFPServer@*");
		CHECK(checksum_ok(d, be16(d) & 0x3ff));
	}
	printf("  no router: a lookup broadcast on Ethernet, '=:AFPServer@*'\n");

	nat2.stop();
	port2.stop();
	return test_result();
}
