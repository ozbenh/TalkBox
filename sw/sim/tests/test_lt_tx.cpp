/*
 * LocalTalk send: the Encoder's words against a reference waveform,
 * written the way the old send test wrote them (FrameWriter, WaveWriter,
 * below), and Tx in the simulated chip on pair B through TalkBox's line
 * driver (lt_driver.h), heard by the Mac's receiver (scc_rx.h): every
 * packet must come out as it went in, with its FCS good, the largest
 * too, and with many 1s to stuff.
 */
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "tdl_core.h"
#include "sim.h"
#include "tdl_rp2040_sim.h"
#include "tdl_sim_board.h"
#include "tdl_gpio_sim.h"
#include "lt_pair.h"
#include "lt_driver.h"
#include "scc_rx.h"
#include "scc_tx.h"
#include "net/localtalk/rx.h"
#include "net/localtalk/tx.h"
#include "net/localtalk/llap.h"

#include "check.h"

typedef Tdl::Sim::Rp2040 SimChip;

#define LT_TXD_PIN	0
#define LT_RXB_PIN	4

/* The reference: a frame's bits, one a byte, then its samples */
struct FrameWriter {
	std::vector<uint8_t> bits;

	void bit(unsigned int b)	{ bits.push_back(b); }
	void flag()
	{
		for (int i = 0; i < 8; i++)
			bit((0x7e >> i) & 1);
	}
	void packet(const uint8_t *p, unsigned int len)
	{
		uint16_t f = SccTx::fcs(p, len);
		unsigned int run = 0;

		for (unsigned int i = 0; i < len + 2; i++) {
			unsigned int v = i < len ? p[i] : i == len ? f & 0xff : f >> 8;

			for (int k = 0; k < 8; k++) {
				unsigned int b = (v >> k) & 1;

				bit(b);
				run = b ? run + 1 : 0;
				if (run == 5) {
					bit(0);
					run = 0;
				}
			}
		}
	}
};

struct WaveWriter {
	std::vector<uint32_t> words;
	unsigned int n = 0;

	void sample(uint32_t s)
	{
		if (!(n % Lt::Tx::WORD_SAMPLES))
			words.push_back(0);
		words.back() |= s << 3 * (n % Lt::Tx::WORD_SAMPLES);
		n++;
	}
	void fm0(const std::vector<uint8_t> &bits, unsigned int pair)
	{
		uint32_t on = Lt::Tx::enable(pair), level = Lt::Tx::DATA;

		sample(on | level);
		sample(on | level);
		for (uint8_t b : bits) {
			level ^= Lt::Tx::DATA;
			sample(on | level);
			if (!b)
				level ^= Lt::Tx::DATA;
			sample(on | level);
		}
	}
};

static std::vector<uint32_t> ref_wave(unsigned int pair, bool first, unsigned int flags,
				      const std::vector<uint8_t> &p)
{
	FrameWriter f;
	WaveWriter w;

	if (first) {
		for (int i = 0; i < 4; i++)
			w.sample(Lt::Tx::enable(pair));
		for (int i = 0; i < 6; i++)
			w.sample(0);
	} else {
		for (int i = 0; i < 8; i++)
			w.sample(0);
	}
	for (int i = 0; i < 4; i++)
		f.bit(1);
	for (unsigned int i = 0; i < flags; i++)
		f.flag();
	f.packet(p.data(), p.size());
	f.flag();
	for (int i = 0; i < 15; i++)
		f.bit(1);
	w.fm0(f.bits, pair);
	return w.words;
}

static std::vector<uint32_t> encoded(unsigned int pair, Lt::Lead lead,
				     const std::vector<uint8_t> &p, unsigned int *samples)
{
	Lt::Encoder e;
	std::vector<uint32_t> out;
	uint32_t w;

	e.start(pair, p.data(), p.size(), lead);
	while (e.word(&w))
		out.push_back(w);
	*samples = e.samples();
	return out;
}

static std::vector<uint8_t> packet(unsigned int dst, unsigned int src, unsigned int type,
				   unsigned int data_len, unsigned int seed, bool ones)
{
	std::vector<uint8_t> p = { (uint8_t)dst, (uint8_t)src, (uint8_t)type };
	if (data_len) {
		p.push_back((data_len >> 8) & 3);
		p.push_back(data_len & 0xff);
		srand(seed);
		for (unsigned int i = 2; i < data_len; i++)
			p.push_back(ones ? (rand() & 1 ? 0xff : 0xfe) : rand() & 0xff);
	}
	return p;
}

static std::vector<std::vector<uint8_t>> packets()
{
	return {
		packet(5, 254, Lt::Llap_Rts, 0, 1, false),
		packet(254, 5, Lt::Llap_Cts, 0, 2, false),
		packet(0xff, 0xff, Lt::Llap_Enq, 0, 3, false),
		packet(5, 254, Lt::Llap_DdpShort, 2, 4, false),
		packet(5, 254, Lt::Llap_DdpShort, 100, 5, false),
		packet(5, 254, Lt::Llap_DdpLong, 600, 6, false),
		packet(5, 254, Lt::Llap_DdpLong, 600, 7, true),
	};
}

static void test_words()
{
	bool ok = true;

	for (const std::vector<uint8_t> &p : packets()) {
		for (unsigned int pair = 0; pair < 2; pair++) {
			unsigned int samples;
			std::vector<uint32_t> sync = encoded(pair, Lt::Lead_Sync, p, &samples);
			std::vector<uint32_t> answer = encoded(pair, Lt::Lead_Answer, p, &samples);

			ok = ok && sync == ref_wave(pair, true, Lt::Encoder::SYNC_FLAGS, p) &&
			     answer == ref_wave(pair, false, Lt::Encoder::ANSWER_FLAGS, p) &&
			     (samples + 9) / 10 == answer.size();
		}
	}
	CHECK(ok);
	printf("  the Encoder's words are the reference's, %zu packets\n", packets().size());
}

/* Each packet from Tx, both leads, heard on pair B */
static void test_pair(SimChip::Model model)
{
	Sim::Board board(Sim::Scheduler::PACE_FAST);
	Sim::Scheduler &sim = *board.scheduler();
	SimChip chip(&board, model);
	LtPair b(LT_RXB_PIN);
	LtDriver drv(&board, LT_TXD_PIN, LT_TXD_PIN + 2, &b);
	SccRx mac(&sim, &b);
	Lt::Tx tx;
	std::vector<std::vector<uint8_t>> sent = packets();
	bool ok = true;

	auto run_to = [&](Sim::time_ps_t t) {
		while (sim.now() < t)
			board.poll();
	};

	tx.start(LT_TXD_PIN);
	tx.give_pads(Lt::Rx::Pair_B);
	run_to(Sim::ms(1));
	for (const std::vector<uint8_t> &p : sent) {
		for (Lt::Lead lead : { Lt::Lead_Sync, Lt::Lead_Answer }) {
			Tdl::Core::irq_state_t s = Tdl::Core::mask();
			tx.send(Lt::Rx::Pair_B, p.data(), p.size(), lead);
			Tdl::Core::unmask(s);

			Sim::time_ps_t t = sim.now() + Sim::ms(30);
			while (tx.busy() && sim.now() < t)
				run_to(sim.now() + Sim::us(50));
			ok = ok && !tx.busy();
			run_to(sim.now() + Sim::us(600));
		}
	}

	/* Each packet twice, in order; the sync pulses are bursts with no frame */
	size_t n = 0, pulses = 0;
	for (const SccRx::Burst &r : mac.bursts) {
		if (!r.r.len) {
			pulses++;
			continue;
		}
		std::vector<uint8_t> want;
		if (n < 2 * sent.size())
			want = sent[n / 2];
		uint16_t f = SccTx::fcs(want.data(), want.size());
		want.push_back(f & 0xff);
		want.push_back(f >> 8);
		if (r.r.good && r.r.frames == 1 && r.data == want)
			n++;
		else
			ok = false;
	}
	CHECK(ok && n == 2 * sent.size());
	CHECK(pulses == sent.size());
	CHECK(tx.starved() == 0);
	printf("  pair B, %s: %zu of %zu frames heard, %zu sync pulses\n", chip.name(), n,
	       2 * sent.size(), pulses);
}

int main()
{
	Tdl::Core::boot();
	test_words();
	test_pair(SimChip::RP2040);
	test_pair(SimChip::RP2350);
	return test_result();
}
