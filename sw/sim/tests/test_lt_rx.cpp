/*
 * LocalTalk receive: the Mac's transmitter (scc_tx.h) on a pair, the
 * PIO program, its interrupt and the Deframer (net/localtalk/rx.h) in the
 * simulated chip, and the Engine's log and received queue. Every frame
 * must come out as it was sent, its FCS good, the gaps as they were, on
 * both pairs, both chips, at 120 MHz too, with the Mac's rate off by a
 * few percent and some jitter. Frames cut by an abort, or with a bad
 * FCS, must be told as such. The Engine finds the Mac's pair on its own,
 * and hears nothing from the pair it doesn't listen to.
 */
#include "lt_bench.h"

#include "check.h"

/* Listen to the Mac's pair, answer and keep everything: every data packet to dst comes
 * out on the received queue
 */
static void listen(LtBench *w, bool pair_b, std::initializer_list<uint8_t> nodes)
{
	w->engine.set_cable(pair_b ? Lt::Engine::Cable_Crossed : Lt::Engine::Cable_Straight);
	for (uint8_t n : nodes)
		w->engine.answer(n, true);
	w->run_for(Sim::us(100));
}

/* The log says the burst held p, whole and good */
static bool same_frame(const Lt::BurstLog *l, const std::vector<uint8_t> &p)
{
	return l->good && l->frames == 1 && !l->aborted && l->len == p.size() + 2 &&
	       l->hdr[0] == p[0] && l->hdr[1] == p[1] && l->hdr[2] == p[2];
}

/* Frames of all sizes, some gaps between them, on one pair */
static void test_frames(const char *what, SimChip::Model model, uint32_t hz,
			const SccTx::Config *config, bool pair_b)
{
	LtBench w(model, hz);
	SccTx tx(&w.sim, pair_b ? &w.b : &w.a, config);
	std::vector<std::vector<uint8_t>> sent = {
		lt_packet(5, 254, Lt::Llap_Rts),
		lt_packet(254, 5, Lt::Llap_Cts),
		lt_packet(6, 254, Lt::Llap_DdpShort, 2, 3),	/* the smallest data packet */
		lt_packet(6, 254, Lt::Llap_DdpShort, 100, 4),
		lt_packet(255, 7, Lt::Llap_DdpLong, 600, 5),	/* the largest */
		lt_packet(0x3c, 0x3c, Lt::Llap_Enq),
	};

	/* Node 5 and 0x3c not answered: no CTS, no ACK, on the pair we drive */
	listen(&w, pair_b, { 6 });
	w.engine.deliver_control(true);

	/* Gaps from 400 us to a few ms */
	Sim::time_ps_t t = w.sim.now() + Sim::ms(1);
	for (size_t i = 0; i < sent.size(); i++) {
		tx.send(t, sent[i].data(), sent[i].size());
		t = tx.done() + Sim::us(400 + 700 * i);
	}
	w.run_to(tx.done() + Sim::ms(1));

	std::vector<Lt::BurstLog> got = w.framed();
	bool ok = got.size() == sent.size();
	for (size_t i = 0; ok && i < sent.size(); i++) {
		ok = got[i].pair == (pair_b ? Lt::Rx::Pair_B : Lt::Rx::Pair_A) &&
		     same_frame(&got[i], sent[i]);
		if (!ok) {
			printf("  %s: frame %zu (%zu bytes):\n", what, i, sent[i].size());
			Lt::print(&got[i], stdout);
		}
	}
	if (got.size() != sent.size())
		printf("  %s: %zu frames out of %zu\n", what, got.size(), sent.size());
	CHECK(ok);

	/* The data packets, and the ENQ, whole on the received queue */
	std::vector<std::vector<uint8_t>> want = { sent[2], sent[3], sent[4], sent[5] };
	CHECK(w.received == want);

	/* The sync pulses: one burst with no frame before each frame */
	if (config->sync)
		CHECK(w.log.size() == 2 * sent.size());
	printf("  %s, %s at %u MHz, pair %c: %zu frames\n", what, w.chip.name(),
	       w.chip.sys_clk_hz() / 1000000, pair_b ? 'B' : 'A', got.size());
}

/* A frame cut by seven 1s, and one with a bad FCS */
static void test_bad(SimChip::Model model)
{
	LtBench w(model);
	SccTx tx(&w.sim, &w.a);
	std::vector<uint8_t> bits;
	auto byte = [&bits](uint8_t v) {
		for (int i = 0; i < 8; i++)
			bits.push_back((v >> i) & 1);
	};

	listen(&w, false, { 5 });

	/* Flags, three bytes with no five 1s in a row, then an abort */
	byte(0x7e); byte(0x7e);
	byte(0x05); byte(0x12); byte(0x81);
	for (int i = 0; i < 10; i++)
		bits.push_back(1);
	std::vector<uint8_t> packed((bits.size() + 7) / 8);
	for (size_t i = 0; i < bits.size(); i++)
		packed[i / 8] |= bits[i] << (i % 8);
	tx.send_bits(w.sim.now() + Sim::ms(1), packed.data(), bits.size());

	/* A packet whose FCS is wrong: sent as raw bits too */
	bits.clear();
	byte(0x7e); byte(0x7e);
	byte(0x05); byte(0x12); byte(0x84); byte(0x00); byte(0x00);
	byte(0x7e);
	for (int i = 0; i < 15; i++)
		bits.push_back(1);
	packed.assign((bits.size() + 7) / 8, 0);
	for (size_t i = 0; i < bits.size(); i++)
		packed[i / 8] |= bits[i] << (i % 8);
	tx.send_bits(tx.done() + Sim::ms(1), packed.data(), bits.size());
	w.run_to(tx.done() + Sim::ms(1));

	std::vector<Lt::BurstLog> got = w.framed();
	CHECK(got.size() == 2);
	if (got.size() == 2) {
		CHECK(got[0].aborted && !got[0].frames && got[0].what == Lt::What_Bad);
		CHECK(!got[1].good && !got[1].frames && got[1].len == 5 && got[1].hdr[2] == 0x84 &&
		      got[1].what == Lt::What_Bad);
	}
	CHECK(w.engine.stats()->bad == 2);
	printf("  aborted and bad FCS, %s: %zu bursts with a frame\n", w.chip.name(), got.size());
}

/* The gaps between bursts' ends and starts, as the Mac left them, to a few us (the
 * timer's 1 us, the interrupt's delay, the missing clock's 1.5 cells)
 */
static void test_gaps(SimChip::Model model)
{
	LtBench w(model);
	SccTx::Config c = SccTx::DEFAULT;
	c.sync = false;
	SccTx tx(&w.sim, &w.a, &c);
	std::vector<uint8_t> p = lt_packet(5, 254, Lt::Llap_Rts);
	std::vector<Sim::time_ps_t> want;

	listen(&w, false, {});
	Sim::time_ps_t t = w.sim.now() + Sim::ms(1);
	for (int i = 0; i < 5; i++) {
		tx.send(t, p.data(), p.size());
		Sim::time_ps_t gap = Sim::us(150 + 100 * i);
		/* From the last change (the driver then holds) to the next frame */
		want.push_back(gap + c.hold);
		t = tx.done() + gap;
	}
	w.run_to(tx.done() + Sim::ms(1));

	bool ok = w.log.size() == 5;
	for (size_t i = 1; ok && i < w.log.size(); i++) {
		long got = (long)(w.log[i].start - (w.log[i - 1].start + w.log[i - 1].length));
		long exp = want[i - 1] / Sim::us(1);
		/* The burst ends 1.5 cells (6.5 us) after the last change */
		ok = got > exp - 15 && got < exp + 5;
		if (!ok)
			printf("  gap %zu: %ld us, expected about %ld\n", i, got, exp);
	}
	CHECK(ok);
	printf("  gaps, %s: %zu bursts\n", w.chip.name(), w.log.size());
}

/* Frames on both pairs, the Engine listening to pair B: only pair B's come out */
static void test_one_pair(SimChip::Model model)
{
	LtBench w(model);
	SccTx tx_a(&w.sim, &w.a), tx_b(&w.sim, &w.b);
	std::vector<uint8_t> p = lt_packet(5, 254, Lt::Llap_Rts);

	listen(&w, true, {});
	Sim::time_ps_t t = w.sim.now() + Sim::ms(1);
	for (int i = 0; i < 3; i++) {
		tx_a.send(t, p.data(), p.size());
		tx_b.send(t + Sim::us(100), p.data(), p.size());
		t = tx_b.done() + Sim::us(400);
	}
	w.run_to(tx_b.done() + Sim::ms(1));

	std::vector<Lt::BurstLog> got = w.framed();
	bool ok = got.size() == 3;
	for (const Lt::BurstLog &l : w.log)
		ok = ok && l.pair == Lt::Rx::Pair_B;
	for (size_t i = 0; ok && i < got.size(); i++)
		ok = same_frame(&got[i], p);
	CHECK(ok);
	printf("  listening to pair B, %s: %zu frames, all on pair B\n", w.chip.name(), got.size());
}

/* Cable_Auto: the Mac on pair B, sending an ENQ every 100 ms. The Engine must find it
 * within a dwell on each pair, and stay Idle until then.
 */
static void test_detect(SimChip::Model model, bool pair_b)
{
	LtBench w(model);
	SccTx tx(&w.sim, pair_b ? &w.b : &w.a);
	std::vector<uint8_t> enq = lt_packet(0x3c, 0x3c, Lt::Llap_Enq);

	w.run_for(Sim::ms(1));
	CHECK(w.engine.state() == Lt::Engine::State_Idle && w.engine.pair() == -1);
	for (int i = 0; i < 10; i++)
		tx.send(w.sim.now() + Sim::ms(100) * (i + 1), enq.data(), enq.size());

	bool found = w.run_until([&]() {
		return w.engine.state() == Lt::Engine::State_Active;
	}, Sim::ms(1000));
	CHECK(found && w.engine.pair() == (pair_b ? Lt::Rx::Pair_B : Lt::Rx::Pair_A));
	printf("  detection, %s: the Mac's pair %c found at %.0f ms\n", w.chip.name(),
	       w.engine.pair() < 0 ? '?' : 'A' + w.engine.pair(), w.sim.now() / 1e9);
}

int main()
{
	/* What run() would do: this thread is core 0 */
	Tdl::Core::boot();
	static const SimChip::Model MODELS[] = { SimChip::RP2040, SimChip::RP2350 };

	for (SimChip::Model m : MODELS) {
		test_frames("default", m, 0, &SccTx::DEFAULT, false);
		test_frames("default", m, 0, &SccTx::DEFAULT, true);
		test_bad(m);
		test_gaps(m);
		test_one_pair(m);
		test_detect(m, false);
		test_detect(m, true);
	}
	test_frames("default", SimChip::RP2350, 120000000, &SccTx::DEFAULT, false);

	/* The Mac's rate off, some jitter, more flags, ones before them */
	for (double off : { -0.02, -0.01, 0.01, 0.02 }) {
		SccTx::Config c = SccTx::DEFAULT;
		c.offset = off;
		c.jitter = Sim::ns(100);
		c.flags = 3;
		c.ones_before = 4;
		char what[32];
		snprintf(what, sizeof(what), "rate %+.0f%%", off * 100);
		test_frames(what, SimChip::RP2350, 0, &c, false);
		test_frames(what, SimChip::RP2040, 0, &c, true);
	}
	return test_result();
}
