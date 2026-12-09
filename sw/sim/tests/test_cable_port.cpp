/*
 * The box as the cable's router (At::CablePort), on the LocalTalk bench (lt_bench.h) with
 * the scripted Mac (lt_mac.h), and the Wi-Fi side fed by a fake router:
 *
 * - The box claims a node ID, and stays silent while the routes are unknown.
 * - Once they are, it broadcasts RTMP Data, answers the Mac's RTMP Request, and its
 *   zone queries: GetMyZone, GetZoneList from two indexes, GetLocalZones.
 * - A route that takes the cable's number: RTMP Data with the new one at once.
 * - Without a router on Wi-Fi: the zone TalkBox.
 * - Stopped and started again while another client has the Engine: it still answers.
 * - Another router's RTMP Data on the cable: the box goes silent.
 */
#include "lt_bench.h"
#include "lt_mac.h"
#include "net/appletalk/cable_port.h"
#include "at_fake_wifi.h"

#include "check.h"

/* The scripted Mac's node ID */
static const uint8_t MAC_NODE = 5;

/* A data packet from the Mac: LLAP, a short DDP header, then data */
static std::vector<uint8_t> mac_ddp(uint8_t dst, uint8_t dsock, uint8_t ssock, uint8_t type,
				    std::vector<uint8_t> data)
{
	unsigned int len = 5 + data.size();
	std::vector<uint8_t> p = { dst, MAC_NODE, Lt::Llap_DdpShort, (uint8_t)(len >> 8),
				   (uint8_t)len, dsock, ssock, type };

	p.insert(p.end(), data.begin(), data.end());
	return p;
}

/* A zone query over ATP from the Mac's socket 0xfd, to the box's node */
static std::vector<uint8_t> zone_query(uint8_t node, uint8_t function, uint16_t index,
				       uint16_t tid)
{
	return mac_ddp(node, Socket_Zip, 0xfd, Ddp_Atp,
		       { Atp::TREQ, 1, (uint8_t)(tid >> 8), (uint8_t)tid, function, 0,
			 (uint8_t)(index >> 8), (uint8_t)index });
}

/* The packets the Mac got of DDP type, to dsock */
static std::vector<std::vector<uint8_t>> got(const Mac &mac, uint8_t type, uint8_t dsock)
{
	std::vector<std::vector<uint8_t>> out;

	for (const std::vector<uint8_t> &p : mac.got)
		if (p.size() >= 8 && p[2] == Lt::Llap_DdpShort && p[7] == type && p[5] == dsock)
			out.push_back(p);
	return out;
}

static uint16_t be16(const uint8_t *p)
{
	return p[0] << 8 | p[1];
}

/* An ATP response's user bytes and names, as "last count: name name" */
static std::string zone_reply(const std::vector<uint8_t> &p)
{
	std::string s = std::to_string(p[12]) + " " + std::to_string(be16(&p[14])) + ":";

	for (size_t i = 16; i < p.size(); i += 1 + p[i])
		s += " " + std::string((const char *)&p[i + 1], p[i]);
	return s;
}

int main()
{
	printf("test_cable_port\n");
	Tdl::Core::boot();
	Sim::eth_tx = capture;

	LtBench w(SimChip::RP2350);
	Mac mac(&w, false, MAC_NODE);
	Wifi wifi(true);
	CablePort port(&w.engine, &wifi.info, &wifi.routes, &wifi.zones);

	w.own_rx = false;
	w.engine.set_cable(Lt::Engine::Cable_Straight);
	w.run_for(Sim::ms(1));

	CablePort *on = &port;
	auto until = [&](auto done, unsigned int ms) {
		return w.run_until([&]() {
			on->run(w.sim.now() / Sim::us(1));
			return done();
		}, Sim::ms(ms));
	};

	/* The node ID, then silence while the routes are unknown */
	port.start();
	CHECK(until([&]() { return w.engine.node() != 0; }, 3000));
	uint8_t node = w.engine.node();
	CHECK(node >= CablePort::NODE_LO && node <= CablePort::NODE_HI);
	std::vector<uint8_t> req = mac_ddp(255, Socket_Rtmp, Socket_Rtmp, Ddp_RtmpRequest,
					   { Rtmp_Request });
	mac.tx.send(w.sim.now(), req.data(), req.size());
	until([&]() { return false; }, 50);
	CHECK(mac.got.empty() && !port.routing() && port.stats()->in == 1);
	printf("  silent: node %u, no answer before the routes\n", node);

	/* The routes known: RTMP Data at once */
	wifi.run();
	uint16_t net = wifi.routes.cable_net();
	CHECK(net != 0);
	CHECK(until([&]() { return !got(mac, Ddp_Rtmp, Socket_Rtmp).empty(); }, 100));
	std::vector<uint8_t> data = got(mac, Ddp_Rtmp, Socket_Rtmp)[0];
	CHECK(data[0] == 255 && data[1] == node && data[6] == Socket_Rtmp);
	CHECK(data.size() == 18 && be16(&data[8]) == net && data[10] == 8 && data[11] == node);
	CHECK(data[12] == 0 && data[13] == 0 && data[14] == Rtmp::VERSION);
	CHECK(be16(&data[15]) == net && data[17] == 0);
	printf("  data: network %u, node %u\n", net, node);

	/* The Mac's RTMP Request: the Response, to it */
	mac.got.clear();
	mac.tx.send(w.sim.now(), req.data(), req.size());
	CHECK(until([&]() { return !mac.got.empty(); }, 100));
	CHECK(mac.got.size() == 1 && mac.got[0][0] == MAC_NODE && mac.got[0][7] == Ddp_Rtmp);
	CHECK(mac.got[0].size() == 12 && be16(&mac.got[0][8]) == net && mac.got[0][11] == node);
	CHECK(port.stats()->rtmp_requests == 1);
	printf("  request: answered\n");

	/* The zone queries */
	struct {
		uint8_t		function;
		uint16_t	index;
		const char *	want;
	} queries[] = {
		{ Zip_GetMyZone, 0, "0 1: QNas" },
		{ Zip_GetZoneList, 1, "1 2: QNas Lab" },
		{ Zip_GetZoneList, 2, "1 1: Lab" },
		{ Zip_GetZoneList, 3, "1 0:" },
		{ Zip_GetLocalZones, 1, "1 1: QNas" },
	};
	uint16_t tid = 0x1234;
	for (const auto &q : queries) {
		mac.got.clear();
		mac.send(zone_query(node, q.function, q.index, tid));
		CHECK(until([&]() { return !mac.got.empty(); }, 100));

		const std::vector<uint8_t> &r = mac.got[0];
		std::string s = zone_reply(r);

		CHECK(r[0] == MAC_NODE && r[5] == 0xfd && r[6] == Socket_Zip && r[7] == Ddp_Atp);
		CHECK(r[8] == (Atp::TRESP | Atp::EOM) && be16(&r[10]) == tid);
		CHECK(s == q.want);
		if (s != q.want)
			printf("  got '%s', want '%s'\n", s.c_str(), q.want);
		tid++;
	}
	printf("  zones: GetMyZone, GetZoneList from 1, 2 and 3, GetLocalZones\n");

	/* A route over the cable's number: RTMP Data with another at once */
	mac.got.clear();
	wifi.route_over(net);
	CHECK(wifi.routes.cable_net() != net);
	CHECK(until([&]() { return !got(mac, Ddp_Rtmp, Socket_Rtmp).empty(); }, 100));
	data = got(mac, Ddp_Rtmp, Socket_Rtmp)[0];
	CHECK(be16(&data[8]) == wifi.routes.cable_net());
	printf("  renumbered: %u, then %u\n", net, wifi.routes.cable_net());

	/* No router on Wi-Fi: the zone TalkBox, after a new start on the same Engine */
	port.stop();
	Wifi alone(false);
	alone.run();
	CablePort port2(&w.engine, &alone.info, &alone.routes, &alone.zones);
	on = &port2;
	port2.start();
	until([&]() { return false; }, 5);
	CHECK(!port2.routing());
	CHECK(until([&]() { return port2.routing(); }, 3000));
	CHECK(w.engine.node() == node);
	mac.got.clear();
	mac.send(zone_query(node, Zip_GetMyZone, 0, tid));
	CHECK(until([&]() { return !got(mac, Ddp_Atp, 0xfd).empty(); }, 100));
	CHECK(zone_reply(got(mac, Ddp_Atp, 0xfd)[0]) == "0 1: TalkBox");
	mac.got.clear();
	mac.send(zone_query(node, Zip_GetZoneList, 1, tid + 1));
	CHECK(until([&]() { return !got(mac, Ddp_Atp, 0xfd).empty(); }, 100));
	CHECK(zone_reply(got(mac, Ddp_Atp, 0xfd)[0]) == "1 1: TalkBox");
	printf("  no router: the zone TalkBox, the same node %u again\n", node);

	/* Stopped and started again, three times, while another client has the Engine,
	 * as the 't' test does in mode Off: it takes and frees what the Mac sends, the
	 * port's leftovers too. Started again, the port arms anew and still answers.
	 */
	for (int i = 0; i < 3; i++) {
		port2.stop();
		for (unsigned int j = 0; j < CablePort::ARMED + 1; j++) {
			mac.tx.send(w.sim.now(), req.data(), req.size());
			w.run_until([&]() {
				Skb *skb;

				while ((skb = w.engine.rx_queues()->received.pop()))
					skb->free();
				port2.run(w.sim.now() / Sim::us(1));
				return false;
			}, Sim::ms(20));
		}
		port2.start();
	}
	until([&]() { return false; }, 5);
	CHECK(!port2.routing());
	CHECK(until([&]() { return port2.routing(); }, 3000));
	node = w.engine.node();
	mac.got.clear();
	mac.send(zone_query(node, Zip_GetMyZone, 0, tid + 2));
	CHECK(until([&]() { return !got(mac, Ddp_Atp, 0xfd).empty(); }, 100));
	if (!got(mac, Ddp_Atp, 0xfd).empty())
		CHECK(zone_reply(got(mac, Ddp_Atp, 0xfd)[0]) == "0 1: TalkBox");
	printf("  stopped and started 3 times, another client between: answers at node %u\n",
	       node);

	/* Another router's RTMP Data on the cable: silence */
	std::vector<uint8_t> other = mac_ddp(255, Socket_Rtmp, Socket_Rtmp, Ddp_Rtmp,
					     { 0, 42, 8, MAC_NODE, 0, 0, 0x82, 0, 42, 0 });
	mac.tx.send(w.sim.now(), other.data(), other.size());
	CHECK(until([&]() { return port2.other_router(); }, 100));
	CHECK(!port2.routing());
	mac.got.clear();
	mac.tx.send(w.sim.now(), req.data(), req.size());
	until([&]() { return false; }, 50);
	CHECK(got(mac, Ddp_Rtmp, Socket_Rtmp).empty());
	printf("  another router: silent\n");

	port2.stop();
	return test_result();
}
