/*
 * The LocalTalk Engine's LLAP, against a scripted Mac on the bench
 * (lt_bench.h): the Mac sends on one pair with its transmitter
 * (scc_tx.h), and hears TalkBox on the other with its receiver
 * (scc_rx.h). It answers an RTS or an ENQ for its node 20 us after
 * hearing it, and sends its own packets with RTS, CTS and data.
 *
 * - The Engine answers the Mac's RTS with a CTS inside the inter-frame
 *   gap, and receives the data that follows.
 * - It answers an ENQ for a node in its answer set with an ACK.
 * - It sends a directed packet with RTS, CTS and data, and a broadcast
 *   with an RTS to 255 then the data, and frees each Skb with its
 *   status.
 * - With no CTS, it gives up after 32 collisions; after five such
 *   dialogs, in Cable_Auto, it goes back to looking for the Mac's pair.
 * - It claims a node ID with ENQs, and takes another when the Mac
 *   already has the one it tried.
 * - It sends the client's ENQ alone, and hands the Mac's ACK up.
 */
#include "lt_bench.h"
#include "lt_mac.h"

#include "check.h"

/* A cell, and the time from a frame's first change to the end of its destination byte:
 * four 1s, the flags, the byte (TalkBox's answers: tx.cpp)
 */
static const double CELL_US = 1e6 / 230400;
static const double TO_DST_US = (4 + 8 * Lt::Encoder::ANSWER_FLAGS + 8) * CELL_US;

/* The Mac's RTS to TalkBox's node, then its data */
static void test_mac_sends(SimChip::Model model)
{
	LtBench w(model);
	Mac mac(&w, false, 5);
	std::vector<uint8_t> p = lt_packet(128, 5, Lt::Llap_DdpShort, 200, 9);

	w.engine.set_cable(Lt::Engine::Cable_Straight);
	w.engine.answer(128, true);
	w.run_for(Sim::ms(1));
	mac.send(p);
	bool ok = w.run_until([&]() { return !w.received.empty(); }, Sim::ms(20));

	CHECK(ok && w.received.size() == 1 && w.received[0] == p);

	/* TalkBox's CTS: from the end of the Mac's RTS to the end of the CTS's destination
	 * byte, inside 200 us
	 */
	double ifg = 0;
	for (const SccRx::Burst &b : mac.rx.bursts)
		if (b.r.good && b.data[2] == Lt::Llap_Cts)
			ifg = (b.start - mac.rts_end) / 1e6 + TO_DST_US;
	CHECK(ifg > 0 && ifg < Lt::IFG_US);
	printf("  the Mac's packet, %s: received, our CTS's IFG %.0f us\n", w.chip.name(), ifg);
}

/* An ENQ for a node in the answer set, and one for a node not in it */
static void test_enq(SimChip::Model model)
{
	LtBench w(model);
	Mac mac(&w, true, 5);
	std::vector<uint8_t> enq = lt_packet(77, 77, Lt::Llap_Enq);
	std::vector<uint8_t> other = lt_packet(78, 78, Lt::Llap_Enq);

	w.engine.set_cable(Lt::Engine::Cable_Crossed);
	w.engine.answer(77, true);
	w.run_for(Sim::ms(1));
	mac.tx.send(w.sim.now(), enq.data(), enq.size());
	mac.tx.send(mac.tx.done() + Sim::ms(1), other.data(), other.size());
	w.run_to(mac.tx.done() + Sim::ms(2));

	unsigned int acks = 0;
	for (uint8_t t : mac.heard)
		acks += t == Lt::Llap_Ack;
	CHECK(acks == 1);
	printf("  ENQs, %s: %u ACK for the node in the answer set\n", w.chip.name(), acks);
}

/* TalkBox sends to the Mac: a directed packet, then a broadcast */
static void test_engine_sends(SimChip::Model model)
{
	LtBench w(model);
	Mac mac(&w, false, 5);
	std::vector<uint8_t> p = lt_packet(5, 128, Lt::Llap_DdpShort, 300, 3);
	std::vector<uint8_t> bc = lt_packet(255, 128, Lt::Llap_DdpShort, 40, 4);

	w.engine.set_cable(Lt::Engine::Cable_Straight);
	w.run_for(Sim::ms(1));
	Skb *s1 = w.send(p);
	Skb *s2 = w.send(bc);
	bool ok = w.run_until([&]() { return mac.got.size() == 2; }, Sim::ms(50));
	w.run_for(Sim::ms(2));

	CHECK(ok && mac.got[0] == p && mac.got[1] == bc);
	CHECK(mac.cts_given == 1);
	CHECK(s1->status == Skb::Status_Sent && s2->status == Skb::Status_Sent);
	CHECK(w.pool.available() + w.armed == 32);
	CHECK(w.engine.stats()->sent == 2);
	printf("  TalkBox's packets, %s: directed and broadcast heard, both Skbs back\n",
	       w.chip.name());
}

/* No CTS: 32 collisions; five such dialogs and an Engine in Cable_Auto goes Idle */
static void test_no_cts(SimChip::Model model)
{
	LtBench w(model);
	Mac mac(&w, false, 5);
	std::vector<uint8_t> enq = lt_packet(5, 5, Lt::Llap_Enq);
	std::vector<uint8_t> p = lt_packet(5, 128, Lt::Llap_DdpShort, 20, 3);

	/* Found through its ENQ */
	mac.tx.send(w.sim.now() + Sim::ms(1), enq.data(), enq.size());
	CHECK(w.run_until([&]() { return w.engine.state() == Lt::Engine::State_Active; },
			  Sim::ms(50)));
	mac.answer_rts = false;

	Skb *skb = w.send(p);
	CHECK(w.run_until([&]() { return w.engine.stats()->failed == 1; }, Sim::ms(500)));
	CHECK(skb->status == Skb::Status_Collisions);
	CHECK(w.engine.stats()->collisions == Lt::MAX_COLLISIONS + 1);
	unsigned int rts = 0;
	for (uint8_t t : mac.heard)
		rts += t == Lt::Llap_Rts;
	CHECK(rts == Lt::MAX_COLLISIONS + 1);
	CHECK(w.engine.state() == Lt::Engine::State_Active);

	for (int i = 0; i < 4; i++)
		w.send(p);
	CHECK(w.run_until([&]() { return w.engine.state() == Lt::Engine::State_Idle; },
			  Sim::ms(2500)));
	CHECK(w.engine.stats()->failed == 5);
	printf("  no CTS, %s: %u RTS for one packet, Idle after %u failed dialogs\n",
	       w.chip.name(), rts, w.engine.stats()->failed);
}

/* Claiming: no one has the hint, so the Engine takes it; then the Mac has it, so the
 * Engine takes another
 */
static void test_claim(SimChip::Model model)
{
	{
		LtBench w(model);
		Mac mac(&w, false, 200);

		mac.answer_enq = false;
		w.engine.set_cable(Lt::Engine::Cable_Straight);
		w.engine.claim(128, 254, 200);
		CHECK(w.run_until([&]() { return w.engine.node() != 0; }, Sim::ms(2000)));
		CHECK(w.engine.node() == 200);
		CHECK(mac.enqs.size() == 20);
		printf("  claim, %s: node %u after %zu ENQs, %.0f ms\n", w.chip.name(),
		       w.engine.node(), mac.enqs.size(), w.sim.now() / 1e9);

		/* Its own ENQ for 200, now answered */
		std::vector<uint8_t> enq = lt_packet(200, 200, Lt::Llap_Enq);
		mac.heard.clear();
		mac.tx.send(w.sim.now(), enq.data(), enq.size());
		w.run_to(mac.tx.done() + Sim::ms(2));
		CHECK(mac.heard.size() == 1 && mac.heard[0] == Lt::Llap_Ack);
	}
	{
		LtBench w(model);
		Mac mac(&w, false, 200);

		w.engine.set_cable(Lt::Engine::Cable_Straight);
		w.engine.claim(128, 254, 200);
		CHECK(w.run_until([&]() { return w.engine.node() != 0; }, Sim::ms(3000)));
		CHECK(w.engine.node() >= 128 && w.engine.node() <= 254 && w.engine.node() != 200);
		CHECK(!mac.enqs.empty() && mac.enqs[0] == 200);
		printf("  claim, %s: the Mac has 200, the Engine took %u\n", w.chip.name(),
		       w.engine.node());
	}
}

/* The client's ENQ for the Mac's node: the Engine sends it alone, and hands the ACK up */
static void test_client_enq(SimChip::Model model)
{
	LtBench w(model);
	Mac mac(&w, false, 5);
	std::vector<uint8_t> enq = lt_packet(5, 5, Lt::Llap_Enq);
	std::vector<uint8_t> ack = lt_packet(5, 5, Lt::Llap_Ack);

	w.engine.set_cable(Lt::Engine::Cable_Straight);
	w.engine.deliver_control(true);
	w.run_for(Sim::ms(1));
	Skb *skb = w.send(enq);
	CHECK(w.run_until([&]() { return !w.received.empty(); }, Sim::ms(20)));
	CHECK(w.received.size() == 1 && w.received[0] == ack);
	CHECK(mac.heard.size() == 1 && mac.heard[0] == Lt::Llap_Enq);
	CHECK(skb->status == Skb::Status_Sent);
	printf("  the client's ENQ, %s: sent alone, the ACK handed up\n", w.chip.name());
}

int main()
{
	Tdl::Core::boot();
	static const SimChip::Model MODELS[] = { SimChip::RP2040, SimChip::RP2350 };

	for (SimChip::Model m : MODELS) {
		test_mac_sends(m);
		test_enq(m);
		test_engine_sends(m);
		test_no_cts(m);
		test_claim(m);
		test_client_enq(m);
	}
	return test_result();
}
