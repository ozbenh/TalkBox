/*
 * Host tests of TalkBox's ADB line driver (src/adb/adb_line_pio.cpp) and its PIO programs,
 * alone on the simulated chip and ADB line: the receiver's words and limits, the
 * transmitter's waveform, collisions, cancels, the SRQ, the alarm. On both chips: RP2040 and
 * RP2350.
 *
 * The driver calls Adb::Engine's handlers: this test compiles the driver's source itself,
 * against a stand-in engine (line_stub/adb_engine.h), which hands them to the rig and passes
 * the line API on.
 */
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "tdl_core.h"
#include "sim.h"
#include "tdl_rp2040_sim.h"
#include "tdl_sim_board.h"
#include "adb_bus.h"
#include "adb_pio_port.h"

#include "adb_line_pio.h"
#include "line_stub/adb_engine.h"
#include "../../src/adb/adb_line_pio.cpp"

#include "check.h"
#include "adb_test_line.h"


/* The chip, the line, the line driver; and what the driver reports, to the stand-in engine */
struct Rig : public Sim::Timer::Client, public Adb::Engine {
	Rig(SimChip::Model model)
		: board(Sim::Scheduler::PACE_FAST), sim(*board.scheduler()), chip(&board, model), bus(&sim),
		  driver(&bus), rec(&bus),
		  port(&bus, "talkbox", ADB_RX_PIN, ADB_TX_PIN),
		  stop(&sim, this), stopped(false)
	{
		attach(&line);
		settle();
		line.configure(ADB_RX_PIN, ADB_TX_PIN);
		start();
	}

	/* Let the pads' synchronizers catch up with the line, high, before
	 * the receiver's first sample (on the hardware, it has been high for
	 * long)
	 */
	void settle() { run_to(Sim::us(1)); }

	/* The driver's timer and interrupt go with the chip */
	~Rig() { line.deinit(); }

	virtual void expired(Sim::Timer *t) { stopped = true; }

	void run_to(Sim::time_ps_t t)
	{
		stopped = false;
		stop.start(t);
		while (!stopped)
			board.poll();
	}
	void run_for(Sim::time_ps_t d) { run_to(sim.now() + d); }

	struct Word {
		Sim::time_ps_t	at;
		uint32_t	value;
	};

	virtual void rx_word(uint32_t word) override { words.push_back({ sim.now(), word }); }
	virtual void tx_result(uint32_t result) override { results.push_back({ sim.now(), result }); }
	virtual void alarm() override { alarms.push_back(sim.now()); }

	/* The falls TalkBox caused, after t */
	std::vector<Recorder::Edge> edges_after(Sim::time_ps_t t)
	{
		std::vector<Recorder::Edge> v;
		for (const Recorder::Edge &e : rec.m_edges)
			if (e.at > t)
				v.push_back(e);
		return v;
	}

	Sim::Board	board;
	Sim::Scheduler &sim;
	SimChip		chip;
	AdbBus		bus;
	Driver		driver;
	Recorder	rec;
	AdbPioPort	port;
	Adb::LineDriverPio line;
	Sim::Timer	stop;
	bool		stopped;
	std::vector<Word> words;
	std::vector<Word> results;
	std::vector<Sim::time_ps_t> alarms;
};

/*
 * The receiver: the length of each level, as the line had it
 */

static void test_rx_levels(SimChip::Model m)
{
	Rig r(m);

	/* Lows and highs of many lengths, at many phases of the state
	 * machine's clock (steps of 130 ns), all under the short limit
	 */
	std::vector<Sim::time_ps_t> lens;
	for (Sim::time_ps_t w = Sim::us(20); w <= Sim::us(90); w += Sim::ns(130))
		lens.push_back(w);
	for (Sim::time_ps_t w : { Sim::us(200), Sim::us(300), Sim::us(400), Sim::us(500) })
		lens.push_back(w);
	r.set_high_limit_short();

	Sim::time_ps_t t = Sim::us(300);
	for (Sim::time_ps_t w : lens) {
		r.driver.low(t, w);
		t += w + w / 2 + Sim::us(10);
	}
	r.run_to(t + Sim::us(100));

	/* Each edge word against the level that ended, from the line's
	 * own changes. The first word is the high the receiver started in.
	 */
	const std::vector<Recorder::Edge> &e = r.rec.m_edges;
	CHECK(r.words.size() == e.size());
	if (r.words.size() != e.size())
		return;
	int64_t min[2] = { INT64_MAX, INT64_MAX }, max[2] = { INT64_MIN, INT64_MIN };
	bool ok = true;
	for (size_t i = 1; i < e.size(); i++) {
		uint32_t w = r.words[i].value;
		bool was_low = !e[i - 1].level;
		CHECK(Line::rx_level(w) == e[i - 1].level);
		Sim::time_ps_t len = e[i].at - e[i - 1].at;
		/* Uncounted: the length less the turns counted, in ns */
		int64_t turns = Line::SHORT_LIMIT - (w & 0x7fffffff);
		int64_t off = (int64_t)(len / 1000) - turns * 1000;
		min[was_low] = std::min(min[was_low], off);
		max[was_low] = std::max(max[was_low], off);
		/* rx_us(): within 1.5 us (the receiver samples the line once
		 * a microsecond, at both ends of the level)
		 */
		int64_t err = (int64_t)Line::rx_us(w) * 1000 - (int64_t)(len / 1000);
		if (err < -1500 || err > 1500) {
			if (ok)
				printf("  %s: %s of %.3f us read as %u us\n", r.chip.name(),
				       was_low ? "low" : "high", us(len), Line::rx_us(w));
			ok = false;
		}
		/* Reported soon after it ended */
		CHECK(r.words[i].at - e[i].at < Sim::ns(3500));
	}
	CHECK(ok);
	if (getenv("SHOW_OFFSETS"))
		printf("  %s: uncounted, low %.3f to %.3f us, high %.3f to %.3f us\n",
		       r.chip.name(), min[1] / 1e3, max[1] / 1e3, min[0] / 1e3, max[0] / 1e3);
}

/* The times between words at and after the ith, as many as there are */
static std::vector<Sim::time_ps_t> gaps(const Rig *r, size_t i)
{
	std::vector<Sim::time_ps_t> v;
	for (size_t k = i + 1; k < r->words.size(); k++)
		v.push_back(r->words[k].at - r->words[k - 1].at);
	return v;
}

/*
 * The limits. Highs have none at first: the idle line gives no words. A
 * low has the short limit, "still low" every limit and 3 us, as does a
 * high once its limit is short, until rx removes it; then the long limit
 * for lows, and back.
 */
static void test_rx_long(SimChip::Model m)
{
	Rig r(m);
	Sim::time_ps_t limit = Sim::us(Line::SHORT_LIMIT);

	/* An idle high of 250 ms, then a low of 3 ms: the high not
	 * measured, 5 "still low", the low's rest
	 */
	r.driver.low(Sim::ms(250), Sim::ms(3));
	r.run_to(Sim::ms(250) - Sim::us(1));
	CHECK(r.words.empty());
	r.run_to(Sim::ms(254));
	std::vector<uint32_t> w;
	for (const Rig::Word &x : r.words)
		w.push_back(x.value);
	CHECK(w.size() == 7);
	if (w.size() != 7)
		return;
	CHECK(Line::rx_level(w[0]) && !Line::rx_still(w[0]) && Line::rx_us(w[0]) == UINT32_MAX);
	for (int i = 1; i <= 5; i++)
		CHECK(w[i] == Line::RX_STILL_LOW);
	CHECK(!Line::rx_level(w[6]) && !Line::rx_still(w[6]));
	std::vector<Sim::time_ps_t> g = gaps(&r, 0);
	for (int i = 1; i < 5; i++)
		CHECK(g[i] >= limit + Sim::us(3) && g[i] <= limit + Sim::us(4));
	CHECK(abs((int)Line::rx_us(w[6]) - (int)(g[5] / Sim::us(1))) <= 2);
	CHECK(abs((int)(Line::rx_us(w[6]) + 5 * (Line::SHORT_LIMIT + 3)) - 3000) <= 3);

	/* The high limit short, from the next high on: a high of 600 us
	 * gives a "still high" after 515 us, and rx removes the limit
	 * itself. The rest of that high isn't measured, and the idle high
	 * after the next low gives no words.
	 */
	r.words.clear();
	r.set_high_limit_short();
	r.driver.low(Sim::ms(254), Sim::us(50));
	r.driver.low(Sim::ms(254) + Sim::us(650), Sim::us(50));
	r.run_to(Sim::ms(300));
	CHECK(r.words.size() == 5);
	if (r.words.size() == 5) {
		CHECK(Line::rx_level(r.words[0].value) && Line::rx_us(r.words[0].value) == UINT32_MAX);
		CHECK(r.words[2].value == Line::RX_STILL_HIGH);
		Sim::time_ps_t d = r.words[2].at - r.words[1].at;
		CHECK(d >= limit + Sim::us(3) && d <= limit + Sim::us(5));
		CHECK(Line::rx_level(r.words[3].value) && Line::rx_us(r.words[3].value) == UINT32_MAX);
		CHECK(!Line::rx_level(r.words[4].value));
	}

	/* The low limit long: a low of 140 ms gives a "still low" every
	 * 65535 us and 3; short again, a low of 600 us gives one after
	 * 514 us
	 */
	r.words.clear();
	r.set_low_limit_long();
	r.driver.low(Sim::ms(300) + Sim::us(100), Sim::ms(140));
	r.run_to(Sim::ms(450));
	CHECK(r.words.size() == 4);
	if (r.words.size() == 4) {
		CHECK(r.words[1].value == Line::RX_STILL_LOW && r.words[2].value == Line::RX_STILL_LOW);
		for (Sim::time_ps_t d : { r.words[1].at - r.words[0].at, r.words[2].at - r.words[1].at })
			CHECK(d >= Sim::us(Line::LONG_LIMIT + 3) && d <= Sim::us(Line::LONG_LIMIT + 4));
		CHECK(!Line::rx_level(r.words[3].value) && Line::rx_us(r.words[3].value) == UINT32_MAX);
	}
	r.set_low_limit_short();
	r.words.clear();
	r.driver.low(Sim::ms(451), Sim::us(600));
	r.run_to(Sim::ms(453));
	CHECK(r.words.size() == 3);
	if (r.words.size() == 3) {
		CHECK(r.words[1].value == Line::RX_STILL_LOW);
		Sim::time_ps_t d = r.words[1].at - r.words[0].at;
		CHECK(d >= limit + Sim::us(3) && d <= limit + Sim::us(4));
		CHECK(!Line::rx_level(r.words[2].value));
		CHECK(abs((int)Line::rx_us(r.words[2].value) - (600 - 514)) <= 3);
	}
}

/*
 * A forced instruction takes one of the program's cycles only when it
 * runs on the same system cycle, one in the divider's (as measured on an
 * RP2350): over 40 phases of the state machine's clock, the highs being
 * counted read at most a turn short in all
 */
static void test_rx_forced(SimChip::Model m)
{
	int64_t turns[2] = { 0, 0 };
	const int phases = 40;

	for (int forced = 0; forced < 2; forced++) {
		Rig r(m);
		r.set_high_limit_short();
		Sim::time_ps_t t = Sim::us(100);
		for (int i = 0; i < phases; i++) {
			/* A high of 200 us and a phase, between lows of 50 */
			Sim::time_ps_t high = Sim::us(200) + i * Sim::ns(25);
			r.driver.low(t, Sim::us(50));
			r.run_to(t + Sim::us(50) + high / 2);
			if (forced)
				r.set_high_limit_short();
			t += Sim::us(50) + high;
			r.driver.low(t, Sim::us(50));
			r.run_to(t + Sim::us(10));
			uint32_t w = r.words.back().value;
			CHECK(Line::rx_level(w));
			turns[forced] += Line::SHORT_LIMIT - (w & 0x7fffffff);
			t += Sim::us(100);
		}
	}
	int64_t lost = turns[0] - turns[1];
	if (getenv("SHOW_TIMES"))
		printf("  forced instruction: %lld turns less over %d highs\n", (long long)lost,
		       phases);
	CHECK(lost >= 0 && lost <= 1);
}

/*
 * Words lost while the CPU doesn't read: two in a row of the same level.
 * The FIFO keeps the first 8 words, which end with a low (the line is
 * then high); those pushed after are lost, starting with a high. The
 * CPU reads during a low: the last word lost is a high, and the next a
 * low, as the last one kept.
 */
static void test_rx_lost(SimChip::Model m)
{
	Rig r(m);

	for (int i = 0; i < 10; i++)
		r.driver.low(Sim::us(1000 + 100 * i), Sim::us(50));
	r.driver.low(Sim::us(2900), Sim::us(200));
	Tdl::Core::irq_state_t state = Tdl::Core::mask();
	r.run_to(Sim::us(3000));
	CHECK(r.words.empty());
	Tdl::Core::unmask(state);
	r.run_to(Sim::us(4000));

	/* The 8 in the FIFO, then the low that ends at 3100 us */
	CHECK(r.words.size() == 9);
	bool lost = false;
	for (size_t i = 1; i < r.words.size(); i++)
		if (Line::rx_level(r.words[i].value) == Line::rx_level(r.words[i - 1].value))
			lost = true;
	CHECK(lost);
}

/*
 * The transmitter
 */

/* The bits of a reply: start bit, data, stop bit */
static std::vector<bool> reply_bits(const uint8_t *data, unsigned int len)
{
	std::vector<bool> b = { true };
	for (unsigned int i = 0; i < len; i++)
		for (int j = 7; j >= 0; j--)
			b.push_back((data[i] >> j) & 1);
	b.push_back(false);
	return b;
}

static const uint8_t KEY_A[] = { 0x00, 0xff };

/* A reply sent after a stop bit at at: on time, the right cells, done */
static void check_reply(Rig *r, Sim::time_ps_t at, const uint8_t *data, unsigned int len,
			unsigned int tlt)
{
	std::vector<bool> bits = reply_bits(data, len);
	Sim::time_ps_t rise = at + STOP_LEN;

	r->results.clear();
	r->driver.low(at, STOP_LEN);
	r->run_to(rise + Sim::us(tlt + 100 * bits.size() + 200));

	std::vector<Low> lows = lows_after(r, rise);
	CHECK(lows.size() == bits.size());
	if (lows.size() != bits.size())
		return;
	/* Tlt = 2T + 4 from the cycle that sees the rise: up to a cycle
	 * (1 us) and the synchronizer (2 system cycles) more
	 */
	Sim::time_ps_t tlt_seen = lows[0].at - rise;
	CHECK(tlt_seen > Sim::us(tlt) && tlt_seen <= Sim::us(tlt + 1) + Sim::ns(20));
	if (getenv("SHOW_TIMES"))
		printf("  %s: Tlt %u: %.3f us\n", r->chip.name(), tlt, us(tlt_seen));
	for (size_t i = 0; i < bits.size(); i++) {
		CHECK(lows[i].len == Sim::us(bits[i] ? 35 : 65));
		if (i)
			CHECK(lows[i].at - lows[i - 1].at == Sim::us(100));
	}
	CHECK(r->results.size() == 1 && r->results[0].value == Line::TX_DONE);
	CHECK(!r->port.pulling());
}

static void test_tx_reply(SimChip::Model m)
{
	struct {
		const uint8_t *	data;
		unsigned int	len;
		unsigned int	tlt;
	} cases[] = {
		{ KEY_A, 2, 160 },
		{ EIGHT, 8, 220 },
		{ EIGHT, 3, 144 },
	};

	for (auto &k : cases) {
		Rig r(m);
		r.tx_send(k.data, k.len, k.tlt);
		check_reply(&r, Sim::us(1000), k.data, k.len, k.tlt);
		/* Again: the OSR has bits left of the last word */
		r.tx_send(k.data, k.len, k.tlt);
		check_reply(&r, r.sim.now() + Sim::us(500), k.data, k.len, k.tlt);
	}

	/* Nothing armed: nothing sent */
	Rig r(m);
	r.driver.low(Sim::us(1000), STOP_LEN);
	r.run_to(Sim::us(3000));
	CHECK(lows_after(&r, Sim::us(1065)).empty() && r.results.empty());
}

/*
 * A collision at each bit: someone else pulls the line while we let go
 */
static void test_tx_collision(SimChip::Model m)
{
	const unsigned int tlt = 160;
	const unsigned int n = 18;

	for (unsigned int k = 0; k < n; k++) {
		Rig r(m);
		Sim::time_ps_t rise = Sim::us(1000) + STOP_LEN;
		Sim::time_ps_t start = rise + Sim::us(tlt);
		/* In Tlt, or in the high of bit k - 1 (from 0) */
		Sim::time_ps_t when = k ? start + Sim::us(100 * (k - 1) + 80) : rise + Sim::us(80);

		r.tx_send(KEY_A, 2, tlt);
		r.driver.low(Sim::us(1000), STOP_LEN);
		r.driver.low(when, Sim::us(10));
		r.run_to(start + Sim::us(100 * n + 500));

		CHECK(r.results.size() == 1);
		if (r.results.size() == 1) {
			CHECK(r.results[0].value != Line::TX_DONE);
			CHECK(Line::tx_collision_bit(r.results[0].value, 2) == k);
			/* Seen within a turn of 2 us, then reported */
			if (getenv("SHOW_TIMES"))
				printf("  %s: collision at bit %u reported after %.3f us\n",
				       r.chip.name(), k, us(r.results[0].at - when));
			CHECK(r.results[0].at - when < Sim::us(6));
		}
		/* We stopped: the line's last low is theirs */
		CHECK(lows_after(&r, when + Sim::us(5)).empty());

		/* Restarted, it sends the next one */
		r.tx_cancel();
		r.tx_send(KEY_A, 2, tlt);
		check_reply(&r, r.sim.now() + Sim::us(500), KEY_A, 2, tlt);
	}
}

/*
 * After a collision, tx waits for the line driver: the data words left in
 * its FIFO are not taken for a new reply, whatever the line does
 */
static void test_tx_parked(SimChip::Model m)
{
	Rig r(m);
	const unsigned int tlt = 160;
	Sim::time_ps_t rise = Sim::us(1000) + STOP_LEN;

	/* 8 bytes: 3 words of bits, 2 still in the FIFO at a collision in
	 * Tlt. Then another device's reply, and another stop bit
	 */
	r.tx_send(EIGHT, 8, tlt);
	r.driver.low(Sim::us(1000), STOP_LEN);
	r.driver.low(rise + Sim::us(80), Sim::us(35));
	for (int i = 0; i < 20; i++)
		r.driver.low(rise + Sim::us(180 + 100 * i), Sim::us(35));
	r.driver.low(Sim::us(5000), STOP_LEN);
	r.run_to(Sim::us(8000));
	CHECK(r.results.size() == 1);
	if (r.results.size() == 1)
		CHECK(Line::tx_collision_bit(r.results[0].value, 8) == 0);
	/* The line's lows are the driver's only */
	std::vector<Low> lows = lows_after(&r, rise);
	CHECK(lows.size() == 22);
	for (const Low &l : lows)
		CHECK(l.len == Sim::us(35) || l.len == STOP_LEN);

	/* Cancelled, it sends the next one */
	r.tx_cancel();
	r.tx_send(KEY_A, 2, tlt);
	check_reply(&r, r.sim.now() + Sim::us(500), KEY_A, 2, tlt);
}

/*
 * Cancels: before the stop bit, and in the middle of the reply
 */
static void test_tx_cancel(SimChip::Model m)
{
	{
		Rig r(m);
		r.tx_send(KEY_A, 2, 160);
		r.run_to(Sim::us(500));
		r.tx_cancel();
		r.driver.low(Sim::us(1000), STOP_LEN);
		r.run_to(Sim::us(4000));
		CHECK(lows_after(&r, Sim::us(1065)).empty() && r.results.empty());
		r.tx_send(KEY_A, 2, 160);
		check_reply(&r, Sim::us(5000), KEY_A, 2, 160);
	}

	/* During the start bit's low, and during the second byte */
	for (unsigned int t : { 10, 1250 }) {
		Rig r(m);
		Sim::time_ps_t start = Sim::us(1000) + STOP_LEN + Sim::us(160);
		r.tx_send(KEY_A, 2, 160);
		r.driver.low(Sim::us(1000), STOP_LEN);
		r.run_to(start + Sim::us(t));
		r.tx_cancel();
		/* Let go of the line on the next system cycle */
		r.run_for(Sim::ns(20));
		CHECK(r.bus.level() && !r.port.pulling());
		r.run_for(Sim::us(3000));
		CHECK(lows_after(&r, start + Sim::us(t)).empty() && r.results.empty());
		r.tx_send(KEY_A, 2, 160);
		check_reply(&r, r.sim.now() + Sim::us(500), KEY_A, 2, 160);
	}
}

/*
 * srq: started before a stop bit, it pulls the line at the stop bit's
 * fall and holds it until stopped. A reply armed meanwhile has its Tlt
 * from srq's release.
 */
static void test_srq(SimChip::Model m)
{
	Rig r(m);

	/* Started while the line is high: nothing until a fall */
	r.run_to(Sim::us(100));
	r.srq_start();
	r.run_for(Sim::us(100));
	CHECK(r.bus.level() && !r.port.pulling());

	/* A stop bit at 1000 us: srq pulls the line right after its fall,
	 * and holds it after the host lets go
	 */
	r.tx_send(KEY_A, 2, 160);
	r.driver.low(Sim::us(1000), STOP_LEN);
	r.run_to(Sim::us(1000) + Sim::ns(100));
	CHECK(r.port.pulling());
	r.run_to(Sim::us(1300));
	CHECK(!r.bus.level() && r.port.pulling());
	r.srq_stop();
	r.run_for(Sim::ns(20));
	CHECK(r.bus.level() && !r.port.pulling());
	r.run_to(Sim::us(3500));
	std::vector<Low> lows = lows_after(&r, Sim::us(1100));
	CHECK(lows.size() == 18);
	if (lows.size() == 18) {
		/* Tlt from the release */
		Sim::time_ps_t tlt = lows[0].at - Sim::us(1300);
		CHECK(tlt > Sim::us(160) && tlt <= Sim::us(161) + Sim::ns(40));
	}
	CHECK(r.results.size() == 1 && r.results[0].value == Line::TX_DONE);

	/* Stopped, it starts over: the next stop bit is the host's alone */
	r.driver.low(Sim::us(4000), STOP_LEN);
	r.run_to(Sim::us(4200));
	lows = lows_after(&r, Sim::us(3999));
	CHECK(lows.size() == 1 && lows[0].len == STOP_LEN);
}

/* The alarm: at its target; missed; cancelled */
static void test_alarm(SimChip::Model m)
{
	Rig r(m);

	r.run_to(Sim::us(100));
	CHECK(r.now_us() == 100);
	CHECK(!r.alarm_at(r.now_us() + 300));
	r.run_to(Sim::us(1000));
	CHECK(r.alarms == std::vector<Sim::time_ps_t>({ Sim::us(400) }));
	CHECK(r.alarm_at(r.now_us()));
	CHECK(!r.alarm_at(r.now_us() + 300));
	r.alarm_cancel();
	r.run_to(Sim::us(2000));
	CHECK(r.alarms.size() == 1);
}

int main()
{
	/* What run() would do: this thread is core 0 */
	Tdl::Core::boot();
	for (SimChip::Model m : MODELS) {
		test_rx_levels(m);
		test_rx_long(m);
		test_rx_forced(m);
		test_rx_lost(m);
		test_tx_reply(m);
		test_tx_collision(m);
		test_tx_parked(m);
		test_tx_cancel(m);
		test_srq(m);
		test_alarm(m);
	}
	return test_result();
}
