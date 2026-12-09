/*
 * Host tests of the ADB models together: the spec host and manager
 * (src/sim/adb_host.h, adb_manager.h) with A9M3501 and A9M0115 keyboards
 * (kbd_a9m.h) on one bus.
 */
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <vector>

#include "sim.h"
#include "adb_bus.h"
#include "adb_host.h"
#include "adb_controller.h"
#include "adb_egret.h"
#include "adb_se.h"
#include "adb_manager.h"
#include "kbd_a9m.h"

#include "check.h"

/* Key events as the Mac got them: address, then the byte */
struct KeyLog : public AdbManager::Listener {
	struct Event {
		unsigned int	addr;
		uint8_t		key;
	};

	virtual void data(AdbManager *mgr, unsigned int addr, const uint8_t *d, unsigned int len)
	{
		for (unsigned int i = 0; i < len && i < 2; i++)
			if (d[i] != 0xff)
				m_events.push_back({ addr, d[i] });
	}

	/* The keys that came from addr, in order */
	std::vector<uint8_t> from(unsigned int addr) const
	{
		std::vector<uint8_t> v;
		for (const Event &e : m_events)
			if (e.addr == addr)
				v.push_back(e.key);
		return v;
	}

	std::vector<Event>	m_events;
};

/* Runs the scheduler to a given time */
struct Runner : public Sim::Timer::Client {
	Runner(Sim::Scheduler *sim) : m_sim(sim), m_stop(sim, this), m_stopped(false) { }

	virtual void expired(Sim::Timer *t) { m_stopped = true; }

	void run_to(Sim::time_ps_t t)
	{
		m_stopped = false;
		m_stop.start(t);
		while (!m_stopped)
			m_sim->poll();
	}

	/* Until the manager polls, or a time limit */
	bool run_until_ready(AdbManager *mgr, Sim::time_ps_t limit)
	{
		while (!mgr->ready() && m_sim->now() < limit)
			run_to(m_sim->now() + Sim::ms(1));
		return mgr->ready();
	}

	Sim::Scheduler *	m_sim;
	Sim::Timer	m_stop;
	bool		m_stopped;
};

static KbdA9M::Config kbd_config(KbdA9M::Model model, int ppm, Sim::time_ps_t power_on)
{
	KbdA9M::Config c = { model, ppm, power_on, false };
	return c;
}

/* The Macs under test */
enum Mac {
	MAC_SPEC,
	MAC_EGRET,
	MAC_SE,
};

static const char *mac_name(Mac m)
{
	return m == MAC_SPEC ? "spec" : m == MAC_EGRET ? "Egret" : "SE";
}

static std::unique_ptr<AdbController> make_controller(Mac m, AdbBus *bus)
{
	if (m == MAC_EGRET)
		return std::unique_ptr<AdbController>(new EgretController(bus, "mac"));
	if (m == MAC_SE)
		return std::unique_ptr<AdbController>(new SeController(bus, "mac"));
	return std::unique_ptr<AdbController>(new SpecController(bus, "mac"));
}

static AdbManager::Procedure procedure(Mac m)
{
	return m == MAC_SE ? AdbManager::SE_ROM : AdbManager::DOCUMENTED;
}

static bool has(const std::vector<uint8_t> &v, std::vector<uint8_t> want)
{
	return v == want;
}

/* One 3501: found at 2, keys in, LEDs out */
static void test_one_keyboard(Mac m)
{
	Sim::Scheduler sim(Sim::Scheduler::PACE_FAST);
	Runner run(&sim);
	AdbBus bus(&sim);
	KeyLog log;
	KbdA9M::Config kc = kbd_config(KbdA9M::A9M3501, 0, Sim::us(100));
	KbdA9M kbd(&bus, "kbd", &kc);
	std::unique_ptr<AdbController> ctlp = make_controller(m, &bus);
	AdbController &ctl = *ctlp;
	AdbManager mac(&sim, &ctl, &log, procedure(m));

	run.run_to(Sim::ms(10));
	mac.start();
	CHECK(run.run_until_ready(&mac, Sim::ms(5000)));
	CHECK(mac.device(2)->present && mac.device(2)->handler == 2);
	/* The SE ROM adds a mouse at 3 whether there is one or not */
	for (unsigned int a = 1; a < 16; a++)
		if (a != 2 && !(m == MAC_SE && a == 3))
			CHECK(!mac.device(a)->present);
	CHECK(kbd.address() == 2 && kbd.addressed());

	/* 'a' (0) down then up, then 's' (1) */
	Sim::time_ps_t t = sim.now();
	run.run_to(t + Sim::ms(20));
	kbd.key(0x00, true);
	run.run_to(t + Sim::ms(60));
	kbd.key(0x00, false);
	run.run_to(t + Sim::ms(100));
	kbd.key(0x01, true);
	kbd.key(0x01, false);
	run.run_to(t + Sim::ms(200));
	CHECK(has(log.from(2), { 0x00, 0x80 }));

	/* LEDs: Caps Lock on (bit 1 low) */
	uint8_t leds[2] = { 0xff, 0x05 };
	mac.listen(2, 2, leds, 2);
	run.run_to(sim.now() + Sim::ms(30));
	CHECK(kbd.leds() == 5);

	CHECK(mac.stats()->errors == 0 && ctl.stats()->errors == 0);
	if (mac.stats()->errors || ctl.stats()->errors)
		printf("  error: %s %s\n", mac.stats()->last_error, ctl.stats()->last_error);
	const KbdA9M::Stats *ks = kbd.stats();
	printf("  %s, one: polls %u, kbd: att %u cmd %u replies %u coll %u aborts %u srq %u\n",
	       mac_name(m), ctl.stats()->polls, ks->attentions, ks->commands, ks->replies,
	       ks->collisions, ks->aborts, ks->srqs);
}

/*
 * Two keyboards at address 2, resolved again and again (a bus reset each
 * time), with both typing at random in between: every key must reach the
 * Mac once, in order, from its keyboard's address. Collisions must
 * happen, or the test isn't testing much.
 *
 * Two keyboards can't always be told apart. When both start their Talk R3
 * reply within 2.5 us and send the same bytes, neither sees the collision
 * and both obey the move (the ROMs do the same). Two of the same kind are
 * prone to it: two 3501s whose seeds stopped at the same value send the
 * same Talk R3 for ever. Any two can meet it by chance (the same random
 * nibble, 1 in 16). Such rounds are counted, not failed.
 */
static void test_two_keyboards(Mac m, KbdA9M::Model m1, KbdA9M::Model m2, unsigned int seed,
			       unsigned int rounds)
{
	std::mt19937 rng(seed);
	std::uniform_int_distribution<int> ppm(-100, 100);
	std::uniform_int_distribution<int> power_us(0, 3000);

	Sim::Scheduler sim(Sim::Scheduler::PACE_FAST);
	Runner run(&sim);
	AdbBus bus(&sim);
	KeyLog log;
	KbdA9M::Config c1 = kbd_config(m1, ppm(rng), Sim::us(power_us(rng)));
	KbdA9M::Config c2 = kbd_config(m2, ppm(rng), Sim::us(power_us(rng)));
	KbdA9M k1(&bus, "kbd1", &c1);
	KbdA9M k2(&bus, "kbd2", &c2);
	KbdA9M *kbds[2] = { &k1, &k2 };
	std::unique_ptr<AdbController> ctlp = make_controller(m, &bus);
	AdbController &ctl = *ctlp;
	AdbManager mac(&sim, &ctl, &log, procedure(m));

	unsigned int collisions = 0, bad_rounds = 0, inseparable = 0;
	run.run_to(Sim::ms(10));
	for (unsigned int round = 0; round < rounds; round++) {
		log.m_events.clear();
		mac.start();
		if (!run.run_until_ready(&mac, sim.now() + Sim::ms(5000))) {
			CHECK(!"address resolution never ended");
			return;
		}
		unsigned int a1 = k1.address(), a2 = k2.address();
		bool ok = a1 != a2 && mac.device(a1)->present && mac.device(a2)->present;
		if (!ok) {
			inseparable++;
			continue;
		}

		/* Each types a few keys: down, then up 30 to 80 ms later */
		std::vector<uint8_t> sent[2];
		std::uniform_int_distribution<int> code(0, 0x32);
		std::uniform_int_distribution<int> hold(30, 80);
		Sim::time_ps_t t0 = sim.now();
		for (unsigned int i = 0; i < 6; i++) {
			for (unsigned int k = 0; k < 2; k++) {
				uint8_t c = code(rng);
				kbds[k]->key(c, true);
				sent[k].push_back(c);
				run.run_to(sim.now() + Sim::ms(hold(rng)));
				kbds[k]->key(c, false);
				sent[k].push_back(c | 0x80);
				run.run_to(sim.now() + Sim::ms(hold(rng)));
			}
		}
		run.run_to(sim.now() + Sim::ms(200));
		(void)t0;
		if (log.from(a1) != sent[0] || log.from(a2) != sent[1]) {
			CHECK(!"keys lost, repeated or misplaced");
			printf("  round %u: kbd1 at %u sent %zu got %zu, kbd2 at %u sent %zu got %zu\n",
			       round, a1, sent[0].size(), log.from(a1).size(),
			       a2, sent[1].size(), log.from(a2).size());
			bad_rounds++;
		}
	}
	collisions = k1.stats()->collisions + k2.stats()->collisions;
	CHECK(collisions > 0);
	/* Some rounds at least must work */
	CHECK(inseparable < rounds);
	CHECK(mac.stats()->errors == 0 && ctl.stats()->errors == 0);
	if (mac.stats()->errors || ctl.stats()->errors)
		printf("  errors %u + %u, last: %s %s\n", mac.stats()->errors, ctl.stats()->errors,
		       mac.stats()->last_error, ctl.stats()->last_error);
	printf("  %s, %s + %s, %u rounds: collisions %u (%u + %u), resets %u + %u, aborts %u + %u, srqs %u + %u, mac srqs %u, inseparable %u, bad rounds %u\n",
	       mac_name(m), m1 == KbdA9M::A9M3501 ? "3501" : "0115",
	       m2 == KbdA9M::A9M3501 ? "3501" : "0115", rounds, collisions, k1.stats()->collisions, k2.stats()->collisions,
	       k1.stats()->resets, k2.stats()->resets, k1.stats()->aborts, k2.stats()->aborts,
	       k1.stats()->srqs, k2.stats()->srqs, ctl.stats()->srqs, inseparable, bad_rounds);
}

int main()
{
	for (Mac m : { MAC_SPEC, MAC_EGRET, MAC_SE }) {
		test_one_keyboard(m);
		test_two_keyboards(m, KbdA9M::A9M3501, KbdA9M::A9M3501, 1, 20);
		test_two_keyboards(m, KbdA9M::A9M3501, KbdA9M::A9M0115, 2, 20);
		test_two_keyboards(m, KbdA9M::A9M0115, KbdA9M::A9M0115, 3, 20);
	}
	return test_result();
}
