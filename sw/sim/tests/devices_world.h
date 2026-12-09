/*
 * The world of the device tests (test_adb_keyboard, test_adb_mouse, test_hid2adb): TalkBox's
 * engine with its keyboard and mouse, on the simulated chip and ADB line, with a spec Mac.
 * hid2adb and its FIFOs, when a test adds them, run on their own loop.
 */
#ifndef __DEVICES_WORLD_H
#define __DEVICES_WORLD_H

#include <memory>
#include <vector>

#include "tdl_core.h"
#include "tdl_poll.h"
#include "sim.h"
#include "tdl_rp2040_sim.h"
#include "tdl_sim_board.h"
#include "adb_bus.h"
#include "adb_pio_port.h"
#include "adb_controller.h"
#include "adb_manager.h"

#include "adb_engine.h"
#include "adb_keyboard.h"
#include "adb_mouse.h"

#include "check.h"

#define ADB_RX_PIN	5
#define ADB_TX_PIN	6

typedef std::vector<uint8_t> Bytes;

/* A key's change, as the Mac got it */
struct Transition {
	unsigned int	code;
	bool		down;

	bool operator==(const Transition &o) const { return code == o.code && down == o.down; }
};

struct World : public Sim::Timer::Client, public AdbManager::Listener {
	World()
		: board(Sim::Scheduler::PACE_FAST), sim(*board.scheduler()),
		  chip(&board, Tdl::Sim::Rp2040::RP2040), bus(&sim),
		  port(&bus, "talkbox", ADB_RX_PIN, ADB_TX_PIN), ctl(new SpecController(&bus, "mac")),
		  mac(&sim, ctl.get(), this, AdbManager::DOCUMENTED), engine(&line),
		  hold(false), stop(&sim, this), stopped(false)
	{
		chip.seed_rand(1);
		engine.add(&kbd);
		engine.add(&mouse);
		kbd.attach(&devices);
		mouse.attach(&devices);
		/* Let the pads' synchronizers catch up with the line first */
		run_to(Sim::us(1));
		line.configure(ADB_RX_PIN, ADB_TX_PIN);
		engine.start();
		run_to(Sim::ms(10));
		CHECK(start_mac());
	}

	/* The driver's timer and interrupt go with the chip */
	~World() { line.deinit(); }

	virtual void expired(Sim::Timer *t) { stopped = true; }

	/* The devices are polled all along, unless held; hid2adb's loop always */
	void run_to(Sim::time_ps_t t)
	{
		stopped = false;
		stop.start(t);
		while (!stopped) {
			board.poll();
			loop.poll();
			if (!hold)
				devices.poll();
		}
	}
	void run_for(Sim::time_ps_t d) { run_to(sim.now() + d); }

	template <typename F> bool run_until(F done, Sim::time_ps_t limit)
	{
		Sim::time_ps_t end = sim.now() + limit;
		while (!done() && sim.now() < end)
			run_for(Sim::ms(1));
		return done();
	}

	/* Autopoll's data, by address */
	virtual void data(AdbManager *m, unsigned int addr, const uint8_t *d, unsigned int len)
	{
		reports[addr & 15].push_back(Bytes(d, d + len));
	}

	/* A Mac OS command, once the controller is free; until it is over, and the frame's end
	 * after it
	 */
	bool command(uint8_t cmd, const uint8_t *data = nullptr, unsigned int len = 0)
	{
		if (!run_until([this] { return !ctl->busy(); }, Sim::ms(100)))
			return false;
		ctl->command(cmd, data, len);
		bool ok = run_until([this] { return !ctl->busy(); }, Sim::ms(100));
		run_for(Sim::ms(1));
		return ok;
	}
	bool listen(unsigned int addr, unsigned int reg, const Bytes &data)
		{ return command(AdbHost::listen_cmd(addr, reg), data.data(), data.size()); }
	bool flush(unsigned int addr)		{ return command(addr << 4 | 1); }

	/* A Talk, autopoll off: what the Mac got */
	Bytes talk(unsigned int addr, unsigned int reg)
	{
		ctl->set_autopoll(false);
		bool ok = command(AdbHost::talk_cmd(addr, reg));
		ctl->set_autopoll(true);
		const AdbHost::Result *r = ctl->host()->last_result();
		CHECK(ok && r->status == AdbHost::Result::OK);
		return Bytes(r->data, r->data + r->len);
	}

	/* Reset the bus, until address resolution is over */
	bool start_mac()
	{
		mac.start();
		bool ok = run_until([this] { return mac.ready(); }, Sim::ms(5000));
		run_for(Sim::ms(1));
		return ok;
	}

	/* Until autopoll has nothing more from the devices for 50 ms */
	void settle()
	{
		size_t n = 0;
		do {
			n = reports[2].size() + reports[3].size();
			run_for(Sim::ms(50));
		} while (n != reports[2].size() + reports[3].size());
	}

	/* The keyboard's R0s as transitions, and clears them. The Power key's R0 (7F 7F,
	 * FF FF) is one transition.
	 */
	std::vector<Transition> keys()
	{
		std::vector<Transition> t;
		for (const Bytes &r : reports[2]) {
			CHECK(r.size() == 2);
			if (r.size() != 2)
				continue;
			for (unsigned int i = 0; i < 2; i++) {
				if (r[i] == 0xff && !(i == 1 && r[0] == 0xff))
					continue;
				t.push_back({ r[i] & 0x7fu, !(r[i] & 0x80) });
				if ((r[i] & 0x7f) == Adb::Keyboard::POWER)
					break;
			}
		}
		reports[2].clear();
		return t;
	}

	Sim::Board	board;
	Sim::Scheduler &sim;
	Tdl::Sim::Rp2040 chip;
	AdbBus		bus;
	AdbPioPort	port;
	std::unique_ptr<AdbController> ctl;
	AdbManager	mac;
	/* Before the devices, which leave them as they go */
	Tdl::PollLoop	loop;
	Tdl::PollLoop	devices;
	Adb::Keyboard	kbd;
	Adb::Mouse	mouse;
	Adb::LineDriverPio line;
	Adb::Engine	engine;
	/* The devices' pollers held */
	bool		hold;
	Sim::Timer	stop;
	bool		stopped;
	std::vector<Bytes> reports[16];
};

/* Nothing went wrong on the line */
static inline void check_clean(World *w)
{
	const Adb::Engine::Stats *s = w->engine.stats();
	CHECK(!s->decode_errors && !s->listen_errors && !s->lost_words && !s->collisions &&
	      !s->late_arms && !s->deadlines && !s->self_check);
	CHECK(!w->mac.stats()->errors && !w->ctl->stats()->errors);
}

#endif /* __DEVICES_WORLD_H */
