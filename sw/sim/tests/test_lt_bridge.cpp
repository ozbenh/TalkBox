/*
 * The LToUDP bridge (net/udp_bridge.h): the scripted Mac on the
 * bench's cable (lt_mac.h), the Engine and the bridge in TalkBox, and a
 * stand-in for Snow on the host's UDP, in the LToUDP group on a port of
 * the test's own, so that it never reaches a real LToUDP network.
 *
 * - The Mac's broadcast reaches UDP behind the bridge's sender ID.
 * - A UDP node's data for the Mac reaches it, through RTS, CTS and data,
 *   and the Engine then answers the Mac's RTS for that node.
 * - The Mac's directed data for the UDP node reaches UDP.
 * - A UDP ENQ for the Mac's node gets an ACK over UDP, from the bridge.
 * - The Engine ACKs the Mac's ENQ for the UDP node itself.
 * - RTS and CTS from UDP never reach the cable.
 * - A node that sends to the group from a port of its own gets a probe; once the
 *   answer comes back, the Mac's directed data for it goes to it unicast.
 * - The bridge answers a probe for the Mac's node.
 * - A node heard from the group's port goes back to multicast.
 */
#include <unistd.h>

#include "lt_bench.h"
#include "lt_mac.h"
#include "net/udp.h"
#include "net/udp_bridge.h"

#include "check.h"

static const uint32_t SNOW_ID = 0x12345678;

/* Snow's side: a socket in the group, its datagrams as byte vectors */
struct Snow {
	Snow(uint16_t port) : pool(16, 4), port(port)
	{
		CHECK(udp.open(port) && udp.join_group(Net::UdpBridge::GROUP));
		udp.receive(&q);
	}

	~Snow()
	{
		udp.close();
	}

	void arm()
	{
		Skb *skb;

		while ((skb = pool.alloc_rx()))
			q.armed.push(skb);
	}

	/* What came, ours left out */
	void collect()
	{
		Skb *skb;

		arm();
		while ((skb = q.received.pop())) {
			std::vector<uint8_t> d(skb->data(), skb->data() + skb->len());
			uint32_t id;

			memcpy(&id, d.data(), 4);
			if (d.size() >= 4 && id != SNOW_ID)
				got.push_back(std::vector<uint8_t>(d.begin() + 4, d.end()));
			skb->free();
		}
	}

	void send(const std::vector<uint8_t> &p)
	{
		Skb *skb = pool.alloc();

		skb->reset(0);
		memcpy(skb->put(4), &SNOW_ID, 4);
		memcpy(skb->put(p.size()), p.data(), p.size());
		udp.send_to(Net::UdpBridge::GROUP, port, skb);
	}

	bool has(const std::vector<uint8_t> &p) const
	{
		for (const std::vector<uint8_t> &g : got)
			if (g == p)
				return true;
		return false;
	}

	SkbPool		pool;
	SkbQueues	q;
	Net::Udp	udp;
	uint16_t	port;
	std::vector<std::vector<uint8_t>> got;
};

/* A peer that knows the probe: the group on the test's port, and a socket of its own
 * that everything goes out from
 */
struct NewSnow {
	static const uint32_t ID = 0x0badcafe;

	NewSnow(uint16_t port) : pool(16, 4), port(port)
	{
		CHECK(group.open(port) && group.join_group(Net::UdpBridge::GROUP));
		group.receive(&gq);
		CHECK(own.open(0));
		own.receive(&oq);
	}

	~NewSnow()
	{
		group.close();
		own.close();
	}

	/* What came: the group's dropped, probes answered, answers and unicast LLAP kept */
	void collect()
	{
		Skb *skb;

		while ((skb = pool.alloc_rx())) {
			(flip ? gq : oq).armed.push(skb);
			flip = !flip;
		}
		while ((skb = gq.received.pop()))
			skb->free();
		while ((skb = oq.received.pop())) {
			const uint8_t *d = skb->data();

			if (skb->len() == 14 && d[4 + Lt::HDR_TYPE] == Net::UdpBridge::PROBE_TYPE &&
			    !memcmp(d + 9, "LTU\x01", 4) && d[13] == Net::UdpBridge::CAP_UNICAST) {
				bridge_ip = skb->src_ip;
				bridge_port = skb->src_port;
				if (!d[4 + Lt::HDR_SRC]) {
					probes++;
					send_probe(0, d[4 + Lt::HDR_DST]);
				} else if (!d[4 + Lt::HDR_DST]) {
					answers.push_back(d[4 + Lt::HDR_SRC]);
				}
			} else if (skb->len() > 4) {
				unicast.push_back(std::vector<uint8_t>(d + 4, d + skb->len()));
			}
			skb->free();
		}
	}

	/* Send the bridge a probe (src 0) or a probe's answer (dst 0) */
	void send_probe(uint8_t dst, uint8_t src)
	{
		Skb *skb = pool.alloc();
		uint8_t probe[14] = { 0, 0, 0, 0, dst, src, Net::UdpBridge::PROBE_TYPE, 0, 7,
				      'L', 'T', 'U', 1, Net::UdpBridge::CAP_UNICAST };

		memcpy(probe, &ID, 4);
		skb->reset(0);
		memcpy(skb->put(14), probe, 14);
		own.send_to(bridge_ip, bridge_port, skb);
	}

	void send(const std::vector<uint8_t> &p)
	{
		Skb *skb = pool.alloc();

		skb->reset(0);
		memcpy(skb->put(4), &ID, 4);
		memcpy(skb->put(p.size()), p.data(), p.size());
		own.send_to(Net::UdpBridge::GROUP, port, skb);
	}

	SkbPool		pool;
	SkbQueues	gq, oq;
	Net::Udp	group, own;
	uint16_t	port;
	unsigned int	probes = 0;
	bool		flip = false;
	uint32_t	bridge_ip = 0;
	uint16_t	bridge_port = 0;
	std::vector<uint8_t> answers;	/* the nodes that answered our probes */
	std::vector<std::vector<uint8_t>> unicast;
};

int main()
{
	Tdl::Core::boot();

	LtBench w(SimChip::RP2350);
	Mac mac(&w, false, 5);
	Net::UdpBridge bridge(&w.engine);
	uint16_t port = 30000 + getpid() % 20000;

	w.own_rx = false;
	w.engine.set_cable(Lt::Engine::Cable_Straight);
	w.run_for(Sim::ms(1));
	CHECK(bridge.start(port));

	Snow snow(port);
	/* What Net::Manager's poll does, and Snow's side */
	auto until = [&](auto done, unsigned int ms) {
		return w.run_until([&]() {
			Net::Udp::poll_all();
			bridge.poll();
			snow.collect();
			return done();
		}, Sim::ms(ms));
	};

	/* The Mac's broadcast, to UDP */
	std::vector<uint8_t> bc = lt_packet(255, 5, Lt::Llap_DdpShort, 30, 1);
	mac.tx.send(w.sim.now(), bc.data(), bc.size());
	CHECK(until([&]() { return snow.has(bc); }, 20));
	CHECK(bridge.stats()->to_udp == 1);

	/* Snow's node 10, to the Mac: the Engine sends it with RTS, CTS and data */
	std::vector<uint8_t> to_mac = lt_packet(5, 10, Lt::Llap_DdpShort, 120, 2);
	snow.send(to_mac);
	CHECK(until([&]() { return !mac.got.empty(); }, 30));
	CHECK(mac.got.size() == 1 && mac.got[0] == to_mac);
	CHECK(bridge.stats()->to_cable == 1 && bridge.stats()->nodes == 1);

	/* The Mac to node 10: the Engine answers the RTS for it, the data goes to UDP */
	std::vector<uint8_t> to_snow = lt_packet(10, 5, Lt::Llap_DdpShort, 200, 3);
	mac.send(to_snow);
	CHECK(until([&]() { return snow.has(to_snow); }, 30));

	/* Snow's ENQ for the Mac's node: the bridge ACKs it over UDP */
	snow.send(lt_packet(5, 5, Lt::Llap_Enq));
	CHECK(until([&]() { return snow.has(lt_packet(5, 5, Lt::Llap_Ack)); }, 20));
	CHECK(bridge.stats()->enq_acks == 1);

	/* The Mac's ENQ for node 10: the Engine ACKs it on the cable */
	std::vector<uint8_t> enq = lt_packet(10, 10, Lt::Llap_Enq);
	mac.heard.clear();
	mac.tx.send(w.sim.now(), enq.data(), enq.size());
	w.run_for(Sim::ms(3));
	CHECK(mac.heard.size() == 1 && mac.heard[0] == Lt::Llap_Ack);

	/* RTS and CTS from UDP stay off the cable */
	size_t heard = mac.heard.size();
	snow.send(lt_packet(5, 10, Lt::Llap_Rts));
	snow.send(lt_packet(5, 10, Lt::Llap_Cts));
	CHECK(until([&]() { return bridge.stats()->dropped == 2; }, 20));
	w.run_for(Sim::ms(2));
	CHECK(mac.heard.size() == heard);

	/* The old Snow sends from the group's port: never a probe, never unicast */
	CHECK(bridge.stats()->unicast_nodes == 0 && bridge.stats()->to_unicast == 0);

	/* A new Snow's node 20 broadcasts: the bridge probes it, the new Snow answers, and
	 * the bridge counts node 20 as unicast
	 */
	NewSnow fresh(port);
	auto until2 = [&](auto done, unsigned int ms) {
		return until([&]() { fresh.collect(); return done(); }, ms);
	};

	std::vector<uint8_t> bc20 = lt_packet(255, 20, Lt::Llap_DdpShort, 40, 4);
	fresh.send(bc20);
	CHECK(until2([&]() { return bridge.stats()->unicast_nodes == 1; }, 50));
	CHECK(fresh.probes == 1);

	/* Another broadcast from node 20 reaches the Mac, and brings no second probe */
	size_t got = mac.got.size();
	fresh.send(bc20);
	CHECK(until2([&]() { return mac.got.size() > got; }, 30));
	CHECK(fresh.probes == 1);

	/* The new Snow probes the Mac's node 5: the bridge answers for it */
	fresh.send_probe(5, 0);
	CHECK(until2([&]() { return !fresh.answers.empty(); }, 30));
	CHECK(fresh.answers.size() == 1 && fresh.answers[0] == 5);

	/* The Mac's directed data for node 20 goes to it unicast; for node 10, the old
	 * Snow's, to the group
	 */
	std::vector<uint8_t> to_20 = lt_packet(20, 5, Lt::Llap_DdpShort, 100, 5);
	mac.send(to_20);
	CHECK(until2([&]() { return !fresh.unicast.empty(); }, 30));
	CHECK(fresh.unicast[0] == to_20 && bridge.stats()->to_unicast == 1);
	std::vector<uint8_t> to_10 = lt_packet(10, 5, Lt::Llap_DdpShort, 60, 6);
	mac.send(to_10);
	CHECK(until2([&]() { return snow.has(to_10); }, 30));
	CHECK(bridge.stats()->to_unicast == 1);

	/* The old Snow takes node 20: the Mac's data for it goes to the group */
	snow.send(lt_packet(255, 20, Lt::Llap_DdpShort, 40, 7));
	CHECK(until2([&]() { return bridge.stats()->unicast_nodes == 0; }, 30));
	std::vector<uint8_t> to_20b = lt_packet(20, 5, Lt::Llap_DdpShort, 80, 8);
	mac.send(to_20b);
	CHECK(until2([&]() { return snow.has(to_20b); }, 30));
	CHECK(bridge.stats()->to_unicast == 1 && fresh.unicast.size() == 1);

	printf("  bridge: %u to UDP (%u unicast), %u to the cable, %u ACK for the cable, "
	       "%u UDP nodes, %u unicast nodes\n", bridge.stats()->to_udp,
	       bridge.stats()->to_unicast, bridge.stats()->to_cable, bridge.stats()->enq_acks,
	       bridge.stats()->nodes, bridge.stats()->unicast_nodes);
	bridge.stop();
	return test_result();
}
