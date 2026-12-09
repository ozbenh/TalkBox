/*
 * Host tests of TalkBox's ADB engine (src/adb/adb_engine.cpp) with fake devices, on the
 * simulated chip and ADB line: alone on the bus with each Mac, with a scripted host, and with
 * Apple's keyboards. On both chips: RP2040 and RP2350. The line driver alone is
 * test_adb_line's.
 */
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "tdl_core.h"
#include "sim.h"
#include "tdl_rp2040_sim.h"
#include "tdl_sim_board.h"
#include "tdl_gpio_sim.h"
#include "adb_bus.h"
#include "adb_pio_port.h"
#include "adb_controller.h"
#include "adb_egret.h"
#include "adb_se.h"
#include "adb_manager.h"
#include "kbd_a9m.h"

#include "tdl_poll.h"

#include "adb_line_pio.h"
#include "adb_engine.h"
#include "adb_device.h"

#include "check.h"
#include "adb_test_line.h"

/*
 * The engine, alone on the bus with a Mac: its controller and Mac OS's
 * ADB Manager (as in test_adb_models). The test plays the devices.
 */
enum Mac {
	MAC_SPEC,
	MAC_EGRET,
	MAC_SE,
};

static const Mac MACS[] = { MAC_SPEC, MAC_EGRET, MAC_SE };

static const char *mac_name(Mac m)
{
	return m == MAC_SPEC ? "spec" : m == MAC_EGRET ? "Egret" : "SE";
}

static AdbController *make_controller(Mac m, AdbBus *bus)
{
	if (m == MAC_EGRET)
		return new EgretController(bus, "mac");
	if (m == MAC_SE)
		return new SeController(bus, "mac");
	return new SpecController(bus, "mac");
}

typedef std::vector<uint8_t> Bytes;

/*
 * A device for the engine's tests. Its poll() counts the resets and the handler
 * changes, and keeps the Listen data, as a device would. The tests post its R0s
 * and set its registers.
 */
struct FakeDevice : public Adb::Device {
	FakeDevice(const char *name, unsigned int address, const uint8_t *handlers)
		: Adb::Device(name, address, handlers), resets(0), handler_changes(0),
		  polling(true) { }

	virtual void poll() override
	{
		uint8_t buf[MAX_LEN];
		unsigned int reg, len;
		DevEvent ev;

		if (!polling)
			return;
		while ((ev = check_event(&reg, buf, &len)) != DevEvent_None) {
			if (ev == DevEvent_Reset)
				resets++;
			else if (ev == DevEvent_HandlerChange)
				handler_changes++;
			else if (ev == DevEvent_RegWrite)
				listens[reg].push_back(Bytes(buf, buf + len));
		}
	}

	bool free() const			{ return r0_free(); }
	bool post(const Bytes &r0)		{ return r0_free() && post_r0(r0.data(), r0.size()); }
	void image(unsigned int reg, const Bytes &data)
		{ set_reg(reg, data.data(), data.size()); }

	/* Resets and Flushes seen */
	unsigned int	resets;
	/* Handler changes seen */
	unsigned int	handler_changes;
	/* Cleared, the device doesn't poll, and its resets stay pending */
	bool		polling;
	std::vector<Bytes> listens[3];
};

static const uint8_t KBD_HANDLERS[] = { 2, 3, 0 };
static const uint8_t MOUSE_HANDLERS[] = { 1, 2, 0 };

#define KBD_NAME	"Apple Extended Keyboard"
#define MOUSE_NAME	"classic mouse"

struct World : public Sim::Timer::Client, public AdbManager::Listener {
	/* Our keyboard and mouse; extra_kbds more keyboards of ours, at 2 too */
	World(Mac m, SimChip::Model model, uint64_t seed, unsigned int extra_kbds = 0)
		: mac_model(m), board(Sim::Scheduler::PACE_FAST), sim(*board.scheduler()), chip(&board, model), bus(&sim),
		  port(&bus, "talkbox", ADB_RX_PIN, ADB_TX_PIN),
		  ctl(make_controller(m, &bus)),
		  mac(&sim, ctl.get(), this, m == MAC_SE ? AdbManager::SE_ROM : AdbManager::DOCUMENTED),
		  kbd(KBD_NAME, 2, KBD_HANDLERS), mouse(MOUSE_NAME, 3, MOUSE_HANDLERS),
		  engine(&line), stop(&sim, this), stopped(false)
	{
		chip.seed_rand(seed);
		engine.add(&kbd);
		engine.add(&mouse);
		kbd.attach(&loop);
		mouse.attach(&loop);
		for (unsigned int i = 0; i < extra_kbds; i++) {
			extra.emplace_back(new FakeDevice("another keyboard", 2, KBD_HANDLERS));
			engine.add(extra.back().get());
			extra.back()->attach(&loop);
		}
		/* Let the pads' synchronizers catch up with the line first */
		run_to(Sim::us(1));
		line.configure(ADB_RX_PIN, ADB_TX_PIN);
		engine.start();
	}

	/* The driver's timer and interrupt go with the chip */
	~World() { line.deinit(); }

	virtual void expired(Sim::Timer *t) { stopped = true; }

	/* The devices are polled all along */
	void run_to(Sim::time_ps_t t)
	{
		stopped = false;
		stop.start(t);
		while (!stopped) {
			board.poll();
			loop.poll();
		}
	}
	void run_for(Sim::time_ps_t d) { run_to(sim.now() + d); }

	/* In steps of 1 ms, up to limit from now */
	template <typename F> bool run_until(F done, Sim::time_ps_t limit)
	{
		Sim::time_ps_t end = sim.now() + limit;
		while (!done() && sim.now() < end)
			run_for(Sim::ms(1));
		return done();
	}

	/* Autopoll's data, and whether someone asked for service in that
	 * transaction
	 */
	struct Report {
		unsigned int	addr;
		Bytes		data;
		bool		srq;
	};
	virtual void data(AdbManager *m, unsigned int addr, const uint8_t *d, unsigned int len)
	{
		reports.push_back({ addr, Bytes(d, d + len), ctl->host()->last_result()->srq });
	}
	std::vector<Bytes> from(unsigned int addr) const
	{
		std::vector<Bytes> v;
		for (const Report &r : reports)
			if (r.addr == addr)
				v.push_back(r.data);
		return v;
	}

	/* A Mac OS command, once the controller is free; and until it is
	 * over, and the frame's end after it (Listen data is delivered then)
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

	/* A Talk, autopoll off: what the Mac got */
	const AdbHost::Result *talk(unsigned int addr, unsigned int reg)
	{
		ctl->set_autopoll(false);
		bool ok = command(AdbHost::talk_cmd(addr, reg));
		ctl->set_autopoll(true);
		CHECK(ok && ctl->host()->last_cmd() == AdbHost::talk_cmd(addr, reg));
		return ctl->host()->last_result();
	}

	/* Reset the bus, until address resolution is over, and the frame's
	 * end after its last Listen
	 */
	bool start_mac()
	{
		mac.start();
		bool ok = run_until([this] { return mac.ready(); }, Sim::ms(5000));
		run_for(Sim::ms(1));
		return ok;
	}

	/* One R0, until it is sent */
	bool send_r0(FakeDevice *d, const Bytes &r0)
	{
		if (!d->post(r0))
			return false;
		return run_until([d] { return d->free(); }, Sim::ms(200));
	}

	Mac		mac_model;
	Sim::Board	board;
	Sim::Scheduler &sim;
	SimChip		chip;
	AdbBus		bus;
	AdbPioPort	port;
	std::unique_ptr<AdbController> ctl;
	AdbManager	mac;
	/* Before the devices, which leave it as they go */
	Tdl::PollLoop	loop;
	FakeDevice	kbd;
	FakeDevice	mouse;
	std::vector<std::unique_ptr<FakeDevice>> extra;
	Adb::LineDriverPio line;
	Adb::Engine	engine;
	Sim::Timer	stop;
	bool		stopped;
	std::vector<Report> reports;
};

/* Nothing went wrong on the line */
static void check_clean(World *w)
{
	const Adb::Engine::Stats *s = w->engine.stats();
	bool ok = !s->decode_errors && !s->listen_errors && !s->lost_words &&
		  !s->odd_lows && !s->collisions && !s->cancels && !s->late_arms &&
		  !s->deadlines && !s->self_check;
	CHECK(ok);
	CHECK(!w->mac.stats()->errors);
	CHECK(!w->ctl->stats()->errors);
	if (!ok || w->mac.stats()->errors || w->ctl->stats()->errors)
		printf("  %s, %s: decode %u, listen %u, lost %u, odd %u, collisions %u, "
		       "cancels %u, late %u, deadlines %u, self-check %u; "
		       "mac %u (%s), controller %u (%s)\n",
		       mac_name(w->mac_model), w->chip.name(), s->decode_errors,
		       s->listen_errors, s->lost_words, s->odd_lows, s->collisions,
		       s->cancels, s->late_arms, s->deadlines, s->self_check,
		       w->mac.stats()->errors, w->mac.stats()->last_error ?: "",
		       w->ctl->stats()->errors, w->ctl->stats()->last_error ?: "");
	if (!ok)
		Adb::RecordPlayer::dump(&w->engine, stdout);
}

static void test_alone(Mac m, SimChip::Model model)
{
	World w(m, model, 1);

	/* Found where they belong, with their handlers */
	w.run_to(Sim::ms(10));
	CHECK(w.start_mac());
	CHECK(w.mac.device(2)->present && w.mac.device(2)->handler == 2);
	CHECK(w.mac.device(3)->present && w.mac.device(3)->handler == 1);
	for (unsigned int a = 4; a < 16; a++)
		CHECK(!w.mac.device(a)->present);
	CHECK(w.kbd.address() == 2 && w.mouse.address() == 3);
	CHECK(w.kbd.resets == 1 && w.mouse.resets == 1);

	/* Keys: each R0 once, in order */
	std::vector<Bytes> keys = {
		{ 0x00, 0xff }, { 0x80, 0xff }, { 0x01, 0x02 }, { 0x81, 0x82 },
		{ 0x7f, 0x7f }, { 0x38, 0xff }, { 0xb8, 0xff },
	};
	CHECK(w.command(0x2c));		/* Talk R0 at 2: autopoll there */
	for (const Bytes &k : keys)
		CHECK(w.send_r0(&w.kbd, k));
	w.run_for(Sim::ms(50));
	CHECK(w.from(2) == keys);

	/* Listen R2, to the keyboard only */
	uint8_t leds[2] = { 0x00, 0x05 };
	w.mac.listen(2, 2, leds, 2);
	CHECK(w.run_until([&w] { return w.kbd.listens[2].size() == 1; }, Sim::ms(100)));
	CHECK(w.kbd.listens[2][0] == Bytes(leds, leds + 2) && w.mouse.listens[2].empty());

	/* Talk R2: the R2 image. The mouse has none */
	w.kbd.image(2, { 0x12, 0xfd });
	const AdbHost::Result *r = w.talk(2, 2);
	CHECK(r->status == AdbHost::Result::OK && r->len == 2 &&
	      r->data[0] == 0x12 && r->data[1] == 0xfd);
	r = w.talk(3, 2);
	CHECK(r->status == AdbHost::Result::NO_REPLY);

	/* Handlers: one it takes, one it doesn't */
	uint8_t h3[2] = { 0x62, 0x03 }, h5[2] = { 0x62, 0x05 }, m2[2] = { 0x63, 0x02 };
	CHECK(w.command(0x2b, h3, 2));
	CHECK(w.command(0x2b, h5, 2));
	CHECK(w.command(0x3b, m2, 2));
	CHECK(w.kbd.handler() == 3 && w.mouse.handler() == 2);

	/* Talk R3: no exceptional event, SRQ enabled, a random address
	 * nibble (Egret clears bit 4: it is 0 anyway), the handler
	 */
	r = w.talk(2, 3);
	CHECK(r->status == AdbHost::Result::OK && r->len == 2 &&
	      (r->data[0] & 0xf0) == 0x60 && r->data[1] == 3);

	/* The mouse */
	std::vector<Bytes> moves = { { 0x01, 0x7f }, { 0x80, 0x81 }, { 0x7f, 0x01 } };
	CHECK(w.command(0x3c));
	for (const Bytes &mv : moves)
		CHECK(w.send_r0(&w.mouse, mv));
	w.run_for(Sim::ms(50));
	CHECK(w.from(3) == moves);

	/* Autopoll off: the keyboard's R0 waits. Its SRQ enable (Listen R3
	 * $00), as the Mac sees it on a Talk to the mouse. Then a Flush
	 * drops the R0, and the keyboard takes it as a reset
	 */
	uint8_t no_srq[2] = { 0x02, 0x00 }, srq[2] = { 0x22, 0x00 };
	w.ctl->set_autopoll(false);
	CHECK(w.command(0x2b, no_srq, 2));
	CHECK(!w.kbd.srq_enabled() && w.kbd.address() == 2);
	CHECK(w.kbd.post(keys[0]));
	CHECK(w.command(0x3c));
	CHECK(!w.ctl->host()->last_result()->srq);
	CHECK(w.command(0x2b, srq, 2));
	CHECK(w.kbd.srq_enabled());
	CHECK(w.command(0x3c));
	CHECK(w.ctl->host()->last_result()->srq);
	CHECK(!w.kbd.free());
	CHECK(w.command(0x21));
	CHECK(w.kbd.free() && w.kbd.resets == 2);
	w.ctl->set_autopoll(true);

	/* SendReset to the keyboard: it alone. The SE's modem resets the
	 * bus instead
	 */
	bool se = m == MAC_SE;
	CHECK(w.command(0x20));
	CHECK(w.kbd.resets == 3 && w.kbd.handler() == 2);
	CHECK(w.mouse.resets == (se ? 2u : 1u) && w.mouse.handler() == (se ? 1u : 2u));
	CHECK(w.engine.stats()->resets == (se ? 2u : 1u));

	/* A bus reset, and the Mac finds them again */
	CHECK(w.start_mac());
	CHECK(w.mac.device(2)->present && w.mac.device(2)->handler == 2);
	CHECK(w.mac.device(3)->present && w.mac.device(3)->handler == 1);
	CHECK(w.kbd.address() == 2 && w.mouse.address() == 3);
	CHECK(w.kbd.resets == 4 && w.mouse.resets == (se ? 3u : 2u));
	CHECK(w.engine.stats()->resets == (se ? 3u : 2u));

	check_clean(&w);
}

/*
 * The registers: Talk R1 and R2 answered from their images of 2 to 8
 * bytes, or not at all; Listen R0 to R2 delivered whole, to the device at
 * the address only
 */
static void test_registers(Mac m, SimChip::Model model)
{
	World w(m, model, 3);

	w.run_to(Sim::ms(10));
	CHECK(w.start_mac());
	for (unsigned int reg : { 1, 2 }) {
		for (unsigned int len : { 2, 5, 8 }) {
			Bytes img(EIGHT, EIGHT + len);
			w.mouse.image(reg, img);
			const AdbHost::Result *r = w.talk(3, reg);
			CHECK(r->status == AdbHost::Result::OK && Bytes(r->data, r->data + r->len) == img);
		}
		w.mouse.image(reg, Bytes());
		CHECK(w.talk(3, reg)->status == AdbHost::Result::NO_REPLY);
	}
	for (unsigned int reg : { 0, 1, 2 }) {
		for (unsigned int len : { 2, 8 }) {
			w.mac.listen(3, reg, EIGHT, len);
			CHECK(w.run_until([&w, reg] { return !w.mouse.listens[reg].empty(); },
					  Sim::ms(100)));
			CHECK(w.mouse.listens[reg] == std::vector<Bytes>({ Bytes(EIGHT, EIGHT + len) }));
			w.mouse.listens[reg].clear();
		}
		CHECK(w.kbd.listens[reg].empty());
	}
	check_clean(&w);
}

/*
 * SRQ: the mouse moves while the Mac autopolls the keyboard; then a key
 * and a move together: the key's reply carries the mouse's SRQ
 */
static void test_srq_mac(Mac m, SimChip::Model model)
{
	World w(m, model, 2);

	w.run_to(Sim::ms(10));
	CHECK(w.start_mac());
	CHECK(w.command(0x2c));

	std::vector<Bytes> moves = { { 0x01, 0x7f }, { 0x80, 0x81 } };
	for (const Bytes &mv : moves)
		CHECK(w.send_r0(&w.mouse, mv));
	w.run_for(Sim::ms(50));
	CHECK(w.from(3) == moves);
	/* At least for the first: then some Macs poll the mouse */
	CHECK(w.engine.stats()->srqs >= 1);
	CHECK(w.ctl->stats()->srqs >= 1);

	/* The keyboard polled again, then both */
	CHECK(w.command(0x2c));
	w.reports.clear();
	Bytes key = { 0x00, 0xff }, mv = { 0x02, 0x02 };
	CHECK(w.kbd.post(key));
	CHECK(w.mouse.post(mv));
	CHECK(w.run_until([&w] { return w.kbd.free() && w.mouse.free(); }, Sim::ms(200)));
	w.run_for(Sim::ms(20));
	CHECK(w.reports.size() == 2);
	if (w.reports.size() == 2) {
		CHECK(w.reports[0].addr == 2 && w.reports[0].data == key && w.reports[0].srq);
		CHECK(w.reports[1].addr == 3 && w.reports[1].data == mv);
	}
	check_clean(&w);
}

/*
 * Two keyboards of ours at 2: the first answers its Talks, the other is
 * taken as collided, so the Mac's address resolution moves them apart;
 * then each one's keys come from its own address
 */
static void test_two_at_one(Mac m, SimChip::Model model)
{
	World w(m, model, 4, 1);
	FakeDevice *other = w.extra[0].get();

	w.run_to(Sim::ms(10));
	CHECK(w.start_mac());
	unsigned int a = w.kbd.address(), b = other->address();
	CHECK(a != b && w.mac.device(a)->present && w.mac.device(b)->present);
	CHECK(w.mac.device(a)->handler == 2 && w.mac.device(b)->handler == 2);

	Bytes k1 = { 0x01, 0xff }, k2 = { 0x02, 0xff };
	CHECK(w.send_r0(&w.kbd, k1));
	CHECK(w.send_r0(other, k2));
	w.run_for(Sim::ms(50));
	CHECK(w.from(a) == std::vector<Bytes>({ k1 }));
	CHECK(w.from(b) == std::vector<Bytes>({ k2 }));
	check_clean(&w);
}

/*
 * The engine with a scripted host on the line, for resets anywhere
 */

/* A receiver word the engine took, as its flight recorder has it (a REC_RX entry's data),
 * with when it appeared there and the engine's stats then
 */
struct Word {
	Sim::time_ps_t	at;
	uint32_t	rec;
	Adb::Engine::Stats stats;
};

static bool rec_level(uint32_t rec)		{ return rec & 1u << 16; }
static bool rec_still(uint32_t rec, bool high)
	{ return rec & 1u << 17 && rec_level(rec) == high; }

struct Bench : public Sim::Timer::Client {
	Bench(SimChip::Model model, bool wired = true)
		: board(Sim::Scheduler::PACE_FAST), sim(*board.scheduler()), chip(&board, model), bus(&sim),
		  driver(&bus), rec(&bus), rx_only(&bus),
		  port(wired ? new AdbPioPort(&bus, "talkbox", ADB_RX_PIN, ADB_TX_PIN) : nullptr),
		  kbd(KBD_NAME, 2, KBD_HANDLERS), mouse(MOUSE_NAME, 3, MOUSE_HANDLERS),
		  engine(&line), seen(0), stop(&sim, this), stopped(false)
	{
		chip.seed_rand(3);
		engine.add(&kbd);
		engine.add(&mouse);
		kbd.attach(&loop);
		mouse.attach(&loop);
		/* Let the pads' synchronizers catch up with the line first */
		run_to(Sim::us(1));
		line.configure(ADB_RX_PIN, ADB_TX_PIN);
		engine.start();
	}

	/* The driver's timer and interrupt go with the chip */
	~Bench() { line.deinit(); }

	virtual void expired(Sim::Timer *t) { stopped = true; }

	/* The devices are polled all along, and the recorder's new entries read */
	void run_to(Sim::time_ps_t t)
	{
		stopped = false;
		stop.start(t);
		while (!stopped) {
			board.poll();
			spy();
			loop.poll();
		}
	}

	/* The recorder's receiver words, stamped as they appear. The entries stay there for
	 * dump()
	 */
	void spy()
	{
		Adb::Recorder *rec = engine.recorder();

		for (; seen < rec->count(); seen++) {
			uint32_t e = rec->entry(seen);
			if ((e >> 20 & 0xf) == Adb::Recorder::REC_RX)
				words.push_back({ sim.now(), e & 0xfffff, *engine.stats() });
		}
	}

	/* The words taken after the edge at t: past the one it pushed */
	std::vector<size_t> after(Sim::time_ps_t t) const
	{
		std::vector<size_t> v;
		for (size_t i = 0; i < words.size(); i++)
			if (words[i].at > t + Sim::us(5))
				v.push_back(i);
		return v;
	}

	/* A command from t: attention 800 us, sync 70 us, the bits, the
	 * stop bit. When its stop bit rises
	 */
	Sim::time_ps_t command(Sim::time_ps_t t, uint8_t cmd, Sim::time_ps_t stop_len = STOP_LEN)
	{
		driver.low(t, Sim::us(800));
		t += Sim::us(800 + 70);
		for (int i = 7; i >= 0; i--) {
			driver.low(t, Sim::us((cmd >> i) & 1 ? 35 : 65));
			t += Sim::us(100);
		}
		driver.low(t, stop_len);
		return t + stop_len;
	}

	/* A Listen from t, its data after a Tlt of 200 us. When its data's
	 * stop bit rises
	 */
	Sim::time_ps_t listen(Sim::time_ps_t t, uint8_t cmd, const Bytes &data)
	{
		std::vector<bool> bits;
		for (uint8_t v : data)
			for (int i = 7; i >= 0; i--)
				bits.push_back((v >> i) & 1);
		return listen_bits(t, cmd, bits);
	}

	/* The same with any bits between the start and stop bits */
	Sim::time_ps_t listen_bits(Sim::time_ps_t t, uint8_t cmd, const std::vector<bool> &bits)
	{
		t = command(t, cmd) + Sim::us(200);
		driver.low(t, Sim::us(35));
		t += Sim::us(100);
		for (bool b : bits) {
			driver.low(t, Sim::us(b ? 35 : 65));
			t += Sim::us(100);
		}
		driver.low(t, Sim::us(65));
		return t + Sim::us(65);
	}

	/* The receive pin follows the line; when unwired, the transmit pin
	 * drives nothing (a hardware fault)
	 */
	struct RxOnly : public AdbBus::Port {
		RxOnly(AdbBus *bus)
			: AdbBus::Port(bus, "rx"),
			  m_rx(Sim::gpio_net(ADB_RX_PIN), "rx", Sim::Pin::DRIVE_HIGH) { }
		~RxOnly() { }
		virtual void edge(Sim::time_ps_t t, bool level)
			{ m_rx.set(level ? Sim::Pin::DRIVE_HIGH : Sim::Pin::DRIVE_LOW); }
		Sim::Pin	m_rx;
	};

	Sim::Board	board;
	Sim::Scheduler &sim;
	SimChip		chip;
	AdbBus		bus;
	Driver		driver;
	Recorder	rec;
	RxOnly		rx_only;
	std::unique_ptr<AdbPioPort> port;
	/* Before the devices, which leave it as they go */
	Tdl::PollLoop	loop;
	FakeDevice	kbd;
	FakeDevice	mouse;
	Adb::LineDriverPio line;
	Adb::Engine	engine;
	unsigned int	seen;
	std::vector<Word> words;
	Sim::Timer	stop;
	bool		stopped;
};

#define TALK_R0_KBD	0x2c
#define RESET_LEN	Sim::ms(3)

/* The line let go, and the engine answers a Talk R0 at 2 again, with the
 * keyboard's R0 (posted now if its stage is free)
 */
static void check_recovers(Bench *b, const char *what)
{
	Sim::time_ps_t t = b->sim.now() + Sim::ms(1);
	Bytes key = { 0x12, 0xff };

	CHECK(b->bus.level() && b->port && !b->port->pulling());
	if (b->kbd.free())
		CHECK(b->kbd.post(key));
	Sim::time_ps_t rise = b->command(t, TALK_R0_KBD);
	b->run_to(rise + Sim::ms(3));
	std::vector<Low> lows = lows_after(b, rise);
	bool ok = lows.size() == 18 && b->kbd.free() && b->bus.level();
	CHECK(ok);
	const Adb::Engine::Stats *s = b->engine.stats();
	CHECK(!s->deadlines && !s->self_check && !s->lost_words);
	if (!ok || s->deadlines || s->self_check || s->lost_words) {
		printf("  %s, %s: %zu lows, deadlines %u, self-check %u, lost %u\n",
		       b->chip.name(), what, lows.size(), s->deadlines, s->self_check,
		       s->lost_words);
		Adb::RecordPlayer::dump(&b->engine, stdout);
	}
}

static void test_resets(SimChip::Model model)
{
	Bytes key = { 0x00, 0xff }, mv = { 0x01, 0x01 };

	/* While armed: the stop bit becomes a reset */
	{
		Bench b(model);
		CHECK(b.kbd.post(key));
		Sim::time_ps_t end = b.command(Sim::us(1000), TALK_R0_KBD, RESET_LEN);
		b.run_to(end + Sim::ms(1));
		CHECK(lows_after(&b, end).empty());
		CHECK(b.engine.stats()->resets == 1 && b.kbd.resets == 1 && b.kbd.free());
		check_recovers(&b, "reset while armed");
	}

	/* During Tlt: someone drives, our transmitter gives up; then the
	 * reset
	 */
	{
		Bench b(model);
		CHECK(b.kbd.post(key));
		Sim::time_ps_t rise = b.command(Sim::us(1000), TALK_R0_KBD);
		b.driver.low(rise + Sim::us(80), RESET_LEN);
		b.run_to(rise + RESET_LEN + Sim::ms(1));
		CHECK(lows_after(&b, rise + Sim::us(80) + RESET_LEN).empty());
		CHECK(b.engine.stats()->resets == 1 && b.engine.stats()->collisions == 1);
		check_recovers(&b, "reset in Tlt");
	}

	/* During our reply */
	{
		Bench b(model);
		CHECK(b.kbd.post(key));
		Sim::time_ps_t rise = b.command(Sim::us(1000), TALK_R0_KBD);
		Sim::time_ps_t at = rise + Sim::us(220 + 450);
		b.driver.low(at, RESET_LEN);
		b.run_to(at + RESET_LEN + Sim::ms(1));
		CHECK(lows_after(&b, at + RESET_LEN).empty());
		CHECK(b.engine.stats()->resets == 1);
		check_recovers(&b, "reset in the reply");
	}

	/* During our SRQ: a Talk to nobody, the mouse wants service */
	{
		Bench b(model);
		CHECK(b.mouse.post(mv));
		Sim::time_ps_t rise = b.command(Sim::us(1000), 0x5c);
		Sim::time_ps_t fall = rise - STOP_LEN;
		b.run_to(rise + Sim::us(400));
		CHECK(b.engine.stats()->srqs == 1);
		CHECK(b.bus.level());
		/* Our SRQ held the stop bit low 300 us, and a few for the
		 * interrupt and the transmitter's cycle
		 */
		std::vector<Low> l = lows_after(&b, fall - 1);
		CHECK(!l.empty() && l[0].len >= Sim::us(300) && l[0].len <= Sim::us(306));

		Sim::time_ps_t r2 = b.command(rise + Sim::ms(1), 0x5c);
		b.driver.low(r2 - STOP_LEN + Sim::us(100), RESET_LEN);
		b.run_to(r2 + RESET_LEN + Sim::ms(1));
		CHECK(b.engine.stats()->srqs == 2 && b.engine.stats()->resets == 1);
		CHECK(b.mouse.free() && b.mouse.resets == 1);
		check_recovers(&b, "reset in our SRQ");
	}

	/* A low of 1.5 to 2 ms: ignored */
	{
		Bench b(model);
		b.driver.low(Sim::us(1000), Sim::us(1800));
		b.run_to(Sim::ms(4));
		CHECK(b.engine.stats()->odd_lows == 1 && !b.engine.stats()->resets);
		check_recovers(&b, "odd low");
	}
}

/*
 * The R0 stage: kept through a collision, and sent at the next Talk R0;
 * dropped by a Flush, whose reset bit makes post_r0() fail until the
 * device takes it; the SRQ, not for the device talked to, nor for one
 * with SRQ disabled; Listen data of 8 bytes
 */
static void test_stage(SimChip::Model model)
{
	Bytes key = { 0x00, 0xff }, mv = { 0x01, 0x01 };

	{
		Bench b(model);
		CHECK(b.kbd.post(key));
		Sim::time_ps_t rise = b.command(Sim::us(1000), TALK_R0_KBD);
		b.driver.low(rise + Sim::us(80), Sim::us(50));
		b.run_to(rise + Sim::ms(3));
		CHECK(b.engine.stats()->collisions == 1 && !b.kbd.free());
		check_recovers(&b, "after a collision");
	}

	{
		Bench b(model);
		CHECK(b.kbd.post(key));
		b.kbd.polling = false;
		Sim::time_ps_t rise = b.command(Sim::us(1000), 0x21);
		b.run_to(rise + Sim::ms(2));
		CHECK(b.kbd.free() && !b.kbd.post(key) && b.kbd.free());
		b.kbd.polling = true;
		b.run_to(b.sim.now() + Sim::us(100));
		CHECK(b.kbd.resets == 1);
		check_recovers(&b, "after a Flush");
	}

	{
		Bench b(model);
		CHECK(b.mouse.post(mv));
		Sim::time_ps_t rise = b.command(Sim::us(1000), 0x3c);
		b.run_to(rise + Sim::ms(3));
		CHECK(b.mouse.free() && !b.engine.stats()->srqs);
		CHECK(b.mouse.post(mv));
		rise = b.command(rise + Sim::ms(3), 0x5c);
		b.run_to(rise + Sim::ms(3));
		CHECK(b.engine.stats()->srqs == 1 && !b.mouse.free());
		rise = b.command(rise + Sim::ms(3), 0x3c);
		b.run_to(rise + Sim::ms(3));
		CHECK(b.engine.stats()->srqs == 1 && b.mouse.free());
		/* Listen R3 to 3: address 3, SRQ disabled */
		rise = b.listen(rise + Sim::ms(3), 0x3b, Bytes({ 0x03, 0x00 }));
		b.run_to(rise + Sim::ms(2));
		CHECK(!b.mouse.srq_enabled() && b.mouse.address() == 3);
		CHECK(b.mouse.post(mv));
		rise = b.command(rise + Sim::ms(2), 0x5c);
		b.run_to(rise + Sim::ms(3));
		CHECK(b.engine.stats()->srqs == 1 && !b.mouse.free());
	}

	{
		Bench b(model);
		Bytes eight(EIGHT, EIGHT + 8);
		Sim::time_ps_t rise = b.listen(Sim::us(1000), 0x29, eight);
		b.run_to(rise + Sim::ms(2));
		CHECK(b.kbd.listens[1] == std::vector<Bytes>({ eight }));
		CHECK(b.mouse.listens[1].empty() && !b.engine.stats()->listen_errors);
	}
}

/*
 * Handlers: a Listen R3 switches the mouse to a handler it accepts, and its poller gets
 * one DevEvent_HandlerChange. A handler it doesn't accept, or the one it has already,
 * changes nothing. A reset puts the default handler back, and drops a change the poller
 * hasn't read yet.
 */
static void test_handlers(SimChip::Model model)
{
	struct Step {
		uint8_t		handler;
		unsigned int	after, changes;
	};
	static const Step STEPS[] = { { 2, 2, 1 }, { 4, 2, 1 }, { 2, 2, 1 }, { 1, 1, 2 } };
	Bench b(model);
	Sim::time_ps_t t = Sim::us(1000);

	for (const Step &st : STEPS) {
		/* Listen R3 to 3 */
		t = b.listen(t, 0x3b, Bytes({ 0x63, st.handler })) + Sim::ms(2);
		b.run_to(t);
		CHECK(b.mouse.handler() == st.after && b.mouse.handler_changes == st.changes);
	}
	CHECK(b.kbd.handler() == 2 && !b.kbd.handler_changes);

	b.mouse.polling = false;
	t = b.listen(t, 0x3b, Bytes({ 0x63, 0x02 })) + Sim::ms(2);
	b.run_to(t);
	CHECK(b.mouse.handler() == 2);
	b.driver.low(t, RESET_LEN);
	t += RESET_LEN + Sim::ms(1);
	b.run_to(t);
	b.mouse.polling = true;
	b.run_to(t + Sim::us(100));
	CHECK(b.mouse.handler() == 1 && b.mouse.resets == 1 && b.mouse.handler_changes == 2);
	check_recovers(&b, "handler changes");
}

/* Within a few us of the receiver's limit and 3 us after t */
static bool after_limit(Sim::time_ps_t at, Sim::time_ps_t t, unsigned int n = 1)
{
	Sim::time_ps_t d = at - t, limit = n * Sim::us(Adb::LineDriverPio::SHORT_LIMIT + 3);
	return d >= limit && d <= limit + Sim::us(n + 6);
}

/*
 * The limits as the engine uses them: a "still high" ends a transaction
 * and a data frame, a "still low" a frame before an attention, the 4th a
 * reset; the low limit long during a reset; no words while idle
 */
static void test_limits(SimChip::Model model)
{
	/* A Talk nobody answers: a "still high" after the stop bit, then
	 * nothing while idle
	 */
	{
		Bench b(model);
		Sim::time_ps_t rise = b.command(Sim::us(1000), 0x7c);
		b.run_to(rise + Sim::ms(100));
		std::vector<size_t> w = b.after(rise);
		CHECK(w.size() == 1);
		if (w.size() == 1) {
			CHECK(rec_still(b.words[w[0]].rec, true));
			CHECK(after_limit(b.words[w[0]].at, rise));
		}
		check_recovers(&b, "Talk to nobody");
	}

	/* A host gone after a command's first bit: the high after it ends
	 * the transaction
	 */
	{
		Bench b(model);
		b.driver.low(Sim::us(1000), Sim::us(800));
		b.driver.low(Sim::us(1870), Sim::us(35));
		b.run_to(Sim::ms(5));
		std::vector<size_t> w = b.after(Sim::us(1905));
		CHECK(w.size() == 1);
		if (w.size() == 1) {
			CHECK(rec_still(b.words[w[0]].rec, true));
			CHECK(after_limit(b.words[w[0]].at, Sim::us(1905)));
		}
		CHECK(!b.engine.stats()->decode_errors);
		check_recovers(&b, "host gone");
	}

	/* A Listen's frame ends at the "still high" after its stop bit: a
	 * frame of 19 bits is bad, known then, and not delivered; one of 2
	 * bytes is delivered then
	 */
	for (unsigned int extra : { 3, 0 }) {
		Bench b(model);
		std::vector<bool> bits(16 + extra, false);
		bits[14] = bits[15] = true;
		Sim::time_ps_t rise = b.listen_bits(Sim::us(1000), 0x2a, bits);
		b.run_to(rise + Sim::ms(2));
		std::vector<size_t> w = b.after(rise);
		CHECK(w.size() == 1);
		if (w.size() == 1) {
			const Word *x = &b.words[w[0]];
			CHECK(rec_still(x->rec, true));
			CHECK(after_limit(x->at, rise));
			CHECK(x->stats.listen_errors == (extra ? 1u : 0u));
			CHECK(b.words[w[0] - 1].stats.listen_errors == 0);
		}
		if (extra)
			CHECK(b.kbd.listens[2].empty());
		else
			CHECK(b.kbd.listens[2] == std::vector<Bytes>({ { 0x00, 0x03 } }));
		check_recovers(&b, "Listen's frame end");
	}

	/* An attention 300 us after a bad frame: the high before it, longer
	 * than a bit cell's, ends the frame, and the attention is one all
	 * the same (a Talk R3 to the mouse, answered)
	 */
	{
		Bench b(model);
		std::vector<bool> bits(19, false);
		Sim::time_ps_t rise = b.listen_bits(Sim::us(1000), 0x2a, bits);
		Sim::time_ps_t fall = rise + Sim::us(300);
		Sim::time_ps_t r3 = b.command(fall, 0x3f);
		b.run_to(r3 + Sim::ms(3));
		std::vector<size_t> w = b.after(rise);
		CHECK(w.size() > 3);
		if (w.size() > 3) {
			const Word *x = &b.words[w[0]];
			CHECK(rec_level(x->rec));
			CHECK(x->stats.listen_errors == 1);
			CHECK(b.words[w[0] - 1].stats.listen_errors == 0);
			CHECK(rec_still(b.words[w[1]].rec, false));
			CHECK(after_limit(b.words[w[1]].at, fall));
			CHECK(b.words[w[2]].stats.attentions == 2);
		}
		CHECK(b.engine.stats()->replies == 1 && b.engine.stats()->listen_errors == 1);
	}

	/* A low of 3 ms: a reset at its 4th "still low", once */
	{
		Bench b(model);
		Sim::time_ps_t fall = Sim::us(1000);
		b.driver.low(fall, RESET_LEN);
		b.run_to(fall + RESET_LEN + Sim::ms(1));
		std::vector<size_t> w = b.after(fall);
		size_t at = w.size();
		for (size_t i = 0; i < w.size() && at == w.size(); i++)
			if (b.words[w[i]].stats.resets)
				at = i;
		CHECK(at == 3);
		if (at == 3) {
			CHECK(rec_still(b.words[w[3]].rec, false));
			CHECK(after_limit(b.words[w[3]].at, fall, 4));
		}
		CHECK(b.engine.stats()->resets == 1 && !b.engine.bus_up());
		check_recovers(&b, "reset");
		CHECK(b.engine.stats()->resets == 1);
	}

	/* The line held low 200 ms: after the reset, a "still low" every
	 * 65 ms only; the limit short again after the rise
	 */
	{
		Bench b(model);
		Sim::time_ps_t fall = Sim::us(1000);
		b.driver.low(fall, Sim::ms(200));
		b.run_to(fall + Sim::ms(200) - Sim::us(10));
		std::vector<size_t> w = b.after(fall);
		/* 4 to the reset, maybe one more of 511 us, 3 of 65535 */
		CHECK(w.size() == 7 || w.size() == 8);
		for (size_t i : w)
			CHECK(rec_still(b.words[i].rec, false));
		if (w.size() >= 7) {
			Sim::time_ps_t d = b.words[w.back()].at -
					   b.words[w[w.size() - 2]].at;
			CHECK(d >= Sim::us(65535) && d <= Sim::us(65545));
		}
		CHECK(b.engine.stats()->resets == 1 && !b.engine.bus_up());
		b.run_to(fall + Sim::ms(201));
		check_recovers(&b, "line held low");
		CHECK(b.engine.stats()->resets == 1 && b.engine.bus_up());
	}
}

/* Too late: the stop bit was over when the engine saw bit 8 */
static void test_late_arm(SimChip::Model model)
{
	Bench b(model);
	Bytes key = { 0x00, 0xff };

	CHECK(b.kbd.post(key));
	Sim::time_ps_t rise = b.command(Sim::us(1000), TALK_R0_KBD);
	/* Interrupts off from bit 8's low to past the stop bit */
	b.run_to(rise - STOP_LEN - Sim::us(80));
	Tdl::Core::irq_state_t irqs = Tdl::Core::mask();
	b.run_to(rise + Sim::us(20));
	Tdl::Core::unmask(irqs);
	b.run_to(rise + Sim::ms(3));
	CHECK(lows_after(&b, rise).empty());
	CHECK(b.engine.stats()->late_arms == 1 && !b.kbd.free());
	check_recovers(&b, "late arming");
}

/* The 8 bits of a byte, the first first */
static std::vector<bool> bits_of(uint8_t v)
{
	std::vector<bool> bits;
	for (int i = 7; i >= 0; i--)
		bits.push_back((v >> i) & 1);
	return bits;
}

/* Send bit cells from t, the one at index at with its own low and high. Return when the
 * last one ends.
 */
static Sim::time_ps_t cells(Bench *b, Sim::time_ps_t t, const std::vector<bool> &bits, int at,
			    Sim::time_ps_t low, Sim::time_ps_t high)
{
	for (size_t i = 0; i < bits.size(); i++) {
		Sim::time_ps_t l = Sim::us(bits[i] ? 35 : 65), h = Sim::us(100) - l;
		if ((int)i == at) {
			l = low;
			h = high;
		}
		b->driver.low(t, l);
		t += l + h;
	}
	return t;
}

/* Bits out of range. In a command, the engine gives it up, and cancels the reply it armed
 * at bit 8. In Listen data, it doesn't deliver the frame.
 */
static void test_bad_bits(SimChip::Model model)
{
	struct Odd {
		int		at;
		unsigned int	low, high;
		const char *	what;
	};
	static const Odd ODD[] = {
		{ 2, 30, 5, "a short high" },
		{ 2, 35, 150, "a long high" },
		{ 4, 10, 90, "a short low" },
		{ 4, 150, 35, "a long low" },
		{ 7, 65, 150, "bit 8's long high" },
	};
	Bytes key = { 0x00, 0xff };

	for (const Odd &o : ODD) {
		Bench b(model);
		CHECK(b.kbd.post(key));
		Sim::time_ps_t t = Sim::us(1000);
		b.driver.low(t, Sim::us(800));
		t = cells(&b, t + Sim::us(870), bits_of(TALK_R0_KBD), o.at, Sim::us(o.low),
			  Sim::us(o.high));
		b.driver.low(t, STOP_LEN);
		Sim::time_ps_t rise = t + STOP_LEN;
		b.run_to(rise + Sim::ms(3));
		const Adb::Engine::Stats *s = b.engine.stats();
		bool ok = lows_after(&b, rise).empty() && s->decode_errors == 1 &&
			  s->cancels == (o.at == 7 ? 1u : 0u) && !b.kbd.free();
		CHECK(ok);
		if (!ok)
			printf("  %s, %s: decode errors %u, cancels %u\n", b.chip.name(), o.what,
			       s->decode_errors, s->cancels);
		check_recovers(&b, o.what);
	}

	/* A Talk to nobody while the mouse wants service, with bit 8's high past the short
	 * limit. The engine ends its SRQ at the "still high", so the stop bit stays 65 us.
	 */
	{
		Bench b(model);
		Bytes mv = { 0x01, 0x01 };
		CHECK(b.mouse.post(mv));
		Sim::time_ps_t t = Sim::us(1000);
		b.driver.low(t, Sim::us(800));
		t = cells(&b, t + Sim::us(870), bits_of(0x5c), 7, Sim::us(65), Sim::us(600));
		b.driver.low(t, STOP_LEN);
		b.run_to(t + Sim::ms(5));
		std::vector<Low> l = lows_after(&b, t - 1);
		const Adb::Engine::Stats *s = b.engine.stats();
		bool ok = l.size() == 1 && l[0].len == STOP_LEN && !s->srqs && !s->resets &&
			  !b.mouse.resets && !b.mouse.free();
		CHECK(ok);
		if (!ok)
			printf("  %s, bit 8's high past the limit: %zu lows, first %llu us, srqs %u,"
			       " resets %u\n", b.chip.name(), l.size(),
			       l.empty() ? 0ull : (unsigned long long)(l[0].len / Sim::us(1)),
			       s->srqs, s->resets);
		check_recovers(&b, "bit 8's high past the limit");
	}

	/* A short high in Listen data: the frame is bad */
	{
		Bench b(model);
		Sim::time_ps_t t = b.command(Sim::us(1000), 0x2a) + Sim::us(200);
		std::vector<bool> bits = { true };
		for (uint8_t v : { 0x00, 0x03 })
			for (bool bit : bits_of(v))
				bits.push_back(bit);
		bits.push_back(false);
		t = cells(&b, t, bits, 6, Sim::us(30), Sim::us(5));
		b.run_to(t + Sim::ms(2));
		const Adb::Engine::Stats *s = b.engine.stats();
		CHECK(b.kbd.listens[2].empty() && s->listen_errors == 1 && !s->decode_errors);
		check_recovers(&b, "Listen data");
	}
}

/* The transmit pin drives nothing: the self-check stops transmitting */
static void test_self_check(SimChip::Model model)
{
	Bench b(model, false);
	Bytes key = { 0x00, 0xff };

	CHECK(b.kbd.post(key));
	Sim::time_ps_t rise = b.command(Sim::us(1000), TALK_R0_KBD);
	b.run_to(rise + Sim::ms(3));
	CHECK(b.engine.stats()->self_check == 1 && b.engine.tx_fault());
	CHECK(!b.kbd.free() && !b.engine.stats()->replies);

	/* Nothing armed while disabled */
	rise = b.command(b.sim.now() + Sim::ms(1), TALK_R0_KBD);
	b.run_to(rise + Sim::ms(3));
	CHECK(b.engine.stats()->self_check == 1 && !b.engine.stats()->replies);
	b.engine.clear_tx_fault();
	CHECK(!b.engine.tx_fault());
}

/*
 * The flight recorder: a Talk R0 answered and a Listen R2, as the dump
 * tells them; read, cleared, and full (the newest dropped, counted)
 */
static void test_recorder(SimChip::Model model)
{
	Bench b(model);
	Bytes key = { 0x00, 0xff };
	Adb::Recorder *rec = b.engine.recorder();

	CHECK(b.kbd.post(key));
	Sim::time_ps_t rise = b.command(Sim::us(1000), TALK_R0_KBD);
	rise = b.listen(rise + Sim::ms(3), 0x2a, Bytes({ 0x00, 0x03 }));
	/* The Listen's frame ends with the next fall */
	b.driver.low(rise + Sim::us(500), Sim::us(800));
	b.run_to(rise + Sim::ms(2));
	CHECK(b.kbd.listens[2] == std::vector<Bytes>({ { 0x00, 0x03 } }));

	char *text = nullptr;
	size_t size = 0;
	FILE *f = open_memstream(&text, &size);
	Adb::RecordPlayer::dump(&b.engine, f);
	fclose(f);
	std::string dump(text, size);
	free(text);
	static const char *const want[] = {
		"command 2c: Talk R0 to 2",
		"Talk R0 to 2 (" KBD_NAME ")",
		"reply armed: " KBD_NAME ", Talk R0, Tlt",
		"reply sent, 18 bits",
		"data, 18 bits: 00 ff +1 bit",
		"command 2a: Listen R2 to 2",
		"Listen R2 to 2 (" KBD_NAME ")",
		"Listen R2 for " KBD_NAME ": 00 03",
		"data, 18 bits: 00 03 +1 bit",
	};
	bool ok = true;
	size_t at = 0;
	for (const char *w : want) {
		size_t p = dump.find(w, at);
		if (p == std::string::npos) {
			printf("  %s: not in the dump, in order: %s\n", b.chip.name(), w);
			ok = false;
		} else {
			at = p;
		}
	}
	CHECK(ok);
	if (!ok || getenv("SHOW_DUMP"))
		fputs(dump.c_str(), stdout);

	/* Read: the oldest taken. Cleared: nothing waiting, then more */
	unsigned int count = rec->count();
	CHECK(count > 40 && !rec->lost());
	uint32_t first = rec->entry(0), e = 0;
	CHECK(rec->read(&e) && e == first && rec->count() == count - 1);
	rec->clear();
	CHECK(rec->count() == 0 && !rec->read(&e));
	b.command(b.sim.now() + Sim::ms(1), 0x5c);
	b.run_to(b.sim.now() + Sim::ms(3));
	CHECK(rec->count() > 0 && rec->count() < count);

	/* Full: the newest dropped and counted; reading makes room */
	for (int i = 0; i < 1000 && rec->count() < Adb::Recorder::SIZE; i++) {
		b.command(b.sim.now() + Sim::ms(1), 0x5c);
		b.run_to(b.sim.now() + Sim::ms(3));
	}
	CHECK(rec->count() == Adb::Recorder::SIZE && rec->lost() > 0);
	uint32_t oldest = rec->entry(0), lost = rec->lost();
	b.command(b.sim.now() + Sim::ms(1), 0x5c);
	b.run_to(b.sim.now() + Sim::ms(3));
	CHECK(rec->entry(0) == oldest && rec->count() == Adb::Recorder::SIZE && rec->lost() > lost);
	for (unsigned int i = 0; i < 100; i++)
		CHECK(rec->read(&e));
	b.command(b.sim.now() + Sim::ms(1), 0x5c);
	b.run_to(b.sim.now() + Sim::ms(3));
	CHECK(rec->count() > Adb::Recorder::SIZE - 100);
	rec->clear();
}

/*
 * Real keyboards (the 3501 and 0115 models, and variants of them) at
 * address 2 with ours, reset and resolved again and again: resolution
 * must separate them all (collisions must happen), and all type at
 * random in between: every key must reach the Mac once, in order, from
 * its keyboard's address. Rounds where two can't be told apart (the same
 * Talk R3 at the same time) are counted, as in test_adb_models.
 *
 * The variants are not Apple's: one answers later (Tlt about 232 us, so
 * ours, 160 to 220 us, always starts first), one has a crystal 5% slow
 * and a Tlt of about 186 us (in our range: either may start first), one
 * a crystal 5% fast.
 */
struct KbdKind {
	const char *	name;
	KbdA9M::Model	model;
	int		ppm;
	unsigned int	tlt_extra;	/* 2.5 us cycles */
};

static const KbdKind KBD_3501 = { "3501", KbdA9M::A9M3501, 0, 0 };
static const KbdKind KBD_0115 = { "0115", KbdA9M::A9M0115, 0, 0 };
static const KbdKind KBD_LATE = { "late", KbdA9M::A9M3501, 0, 30 };
static const KbdKind KBD_SLOW = { "slow", KbdA9M::A9M3501, 50000, 8 };
static const KbdKind KBD_FAST = { "fast", KbdA9M::A9M0115, -50000, 0 };

static void test_keyboards(Mac m, SimChip::Model model, std::vector<const KbdKind *> kinds,
			   unsigned int seed, unsigned int rounds)
{
	std::mt19937 rng(seed);
	std::uniform_int_distribution<int> ppm(-100, 100);
	std::uniform_int_distribution<int> power_us(0, 3000);
	std::uniform_int_distribution<int> code(0, 0x32);
	std::uniform_int_distribution<int> hold(30, 80);

	World w(m, model, seed);
	std::vector<std::unique_ptr<KbdA9M>> kbds;
	std::string names = "ours";
	for (const KbdKind *k : kinds) {
		KbdA9M::Config kc = { k->model, k->ppm + ppm(rng), Sim::us(power_us(rng)), false,
				      k->tlt_extra };
		kbds.emplace_back(new KbdA9M(&w.bus, k->name, &kc));
		names = names + " + " + k->name;
	}
	unsigned int n = kbds.size() + 1;

	/* Our keyboard's R0s: one at a time, the next once it is sent */
	std::vector<Bytes> queue;
	auto run_typing = [&](Sim::time_ps_t d) {
		Sim::time_ps_t end = w.sim.now() + d;
		while (w.sim.now() < end) {
			if (!queue.empty() && w.kbd.free() && w.kbd.post(queue.front()))
				queue.erase(queue.begin());
			w.run_for(Sim::us(500));
		}
	};
	auto keys_from = [&](unsigned int addr) {
		std::vector<uint8_t> v;
		for (const World::Report &r : w.reports)
			if (r.addr == addr)
				for (uint8_t b : r.data)
					if (b != 0xff)
						v.push_back(b);
		return v;
	};
	/* Keyboard i's address: 0 is ours */
	auto address = [&](unsigned int i) {
		return i ? kbds[i - 1]->address() : w.kbd.address();
	};

	unsigned int inseparable = 0, bad_rounds = 0, ours_moved = 0;
	w.run_to(Sim::ms(10));
	for (unsigned int round = 0; round < rounds; round++) {
		if (!w.start_mac()) {
			CHECK(!"address resolution never ended");
			break;
		}
		bool apart = true;
		for (unsigned int i = 0; i < n; i++) {
			apart = apart && w.mac.device(address(i))->present;
			for (unsigned int j = 0; j < i; j++)
				apart = apart && address(i) != address(j);
		}
		if (!apart) {
			inseparable++;
			continue;
		}
		if (w.kbd.address() != 2)
			ours_moved++;
		w.reports.clear();

		/* Each types a few keys in turn: down, then up 30 to 80 ms
		 * later
		 */
		std::vector<std::vector<uint8_t>> sent(n);
		for (unsigned int k = 0; k < 4; k++) {
			for (unsigned int i = 0; i < n; i++) {
				uint8_t c = code(rng);
				for (bool down : { true, false }) {
					uint8_t v = down ? c : c | 0x80;
					if (i)
						kbds[i - 1]->key(c, down);
					else
						queue.push_back({ v, 0xff });
					sent[i].push_back(v);
					run_typing(Sim::ms(hold(rng)));
				}
			}
		}
		run_typing(Sim::ms(200));
		bool ok = true;
		for (unsigned int i = 0; i < n; i++)
			ok = ok && keys_from(address(i)) == sent[i];
		if (!ok) {
			CHECK(!"keys lost, repeated or misplaced");
			for (unsigned int i = 0; i < n; i++)
				printf("  round %u: keyboard %u at %u sent %zu, got %zu\n", round, i,
				       address(i), sent[i].size(), keys_from(address(i)).size());
			bad_rounds++;
		}
	}

	/* Our devices' log, from the start (as long as the recorder held) */
	if (getenv("SHOW_LOG")) {
		Adb::RecordPlayer d(&w.engine, false);
		for (unsigned int i = 0; i < w.engine.recorder()->count(); i++)
			d.entry(w.engine.recorder()->entry(i), stdout);
		d.end(stdout);
	}

	const Adb::Engine::Stats *s = w.engine.stats();
	unsigned int theirs = 0;
	for (auto &k : kbds)
		theirs += k->stats()->collisions;
	CHECK(s->collisions + theirs > 0);
	CHECK(inseparable < rounds);
	bool ok = !s->deadlines && !s->self_check && !s->lost_words && !s->late_arms &&
		  !s->decode_errors && !s->listen_errors && !s->odd_lows;
	CHECK(ok);
	CHECK(!w.mac.stats()->errors && !w.ctl->stats()->errors);
	printf("  %s, %s, %s, %u rounds: collisions %u + %u, ours moved %u, cancels %u, "
	       "srqs %u, mac srqs %u, inseparable %u, bad rounds %u\n",
	       mac_name(m), w.chip.name(), names.c_str(), rounds, s->collisions, theirs,
	       ours_moved, s->cancels, s->srqs, w.ctl->stats()->srqs, inseparable, bad_rounds);
	if (!ok || bad_rounds || w.mac.stats()->errors || w.ctl->stats()->errors) {
		printf("  decode %u, listen %u, lost %u, odd %u, late %u, deadlines %u, "
		       "self-check %u; mac %u (%s), controller %u (%s)\n",
		       s->decode_errors, s->listen_errors, s->lost_words, s->odd_lows,
		       s->late_arms, s->deadlines, s->self_check,
		       w.mac.stats()->errors, w.mac.stats()->last_error ?: "",
		       w.ctl->stats()->errors, w.ctl->stats()->last_error ?: "");
		Adb::RecordPlayer::dump(&w.engine, stdout);
	}
}

int main()
{
	/* What run() would do: this thread is core 0 */
	Tdl::Core::boot();
	for (SimChip::Model m : MODELS) {
		for (Mac mac : MACS) {
			test_alone(mac, m);
			test_registers(mac, m);
			test_srq_mac(mac, m);
			test_two_at_one(mac, m);
			test_keyboards(mac, m, { &KBD_3501 }, 11, 10);
			test_keyboards(mac, m, { &KBD_0115 }, 12, 10);
		}
		test_resets(m);
		test_stage(m);
		test_handlers(m);
		test_limits(m);
		test_late_arm(m);
		test_bad_bits(m);
		test_self_check(m);
		test_recorder(m);
	}
	/* Chains of keyboards: the chip doesn't matter much here */
	for (Mac mac : MACS) {
		test_keyboards(mac, SimChip::RP2350, { &KBD_LATE }, 13, 8);
		test_keyboards(mac, SimChip::RP2350, { &KBD_3501, &KBD_SLOW }, 14, 8);
		test_keyboards(mac, SimChip::RP2350, { &KBD_0115, &KBD_LATE }, 15, 8);
		test_keyboards(mac, SimChip::RP2350, { &KBD_3501, &KBD_FAST }, 16, 8);
	}
	return test_result();
}
