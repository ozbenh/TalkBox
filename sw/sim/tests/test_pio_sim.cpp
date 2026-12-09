/*
 * Host tests of the PIO emulator (TDL's tdl_pio_rp2040_sim.h), the
 * simulated chip's pads (tdl_rp2040_sim.h), its interrupts to a core
 * (InterruptPio), and the SDK stand-ins. On both chips: RP2040 and
 * RP2350.
 */
#include <algorithm>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <vector>
#include <sys/wait.h>
#include <unistd.h>

#include <memory>

#include "tdl_core.h"
#include "tdl_gpio_sim.h"
#include "tdl_pio_rp2040.h"
#include "tdl_common.h"
#include "tdl_rp2040_sim.h"
#include "tdl_sim_board.h"

#include "sim.h"
#include "tdl_timer.h"
#include "adb_bus.h"
#include "adb_pio_port.h"

/* The test programs: their instructions and wraps only (built with
 * PICO_NO_HARDWARE)
 */
#include "test_pio.pio.h"

#include "check.h"

typedef std::vector<uint32_t> Words;

typedef Sim::Rp2040 SimChip;

/* The chip's first block, through the firmware's side */
#define PIO0	Tdl::Pio::block(0)
typedef Sim::PioBlock PioSim;
typedef Sim::PioSmConfig PioSmConfig;

/* A board and a chip of its own (one at a time), what drives the pads'
 * inputs, and a way to run it to a given time
 */
struct Rig : public Sim::Timer::Client {
	Rig(SimChip::Model model, uint32_t hz = 0)
		: board(Sim::Scheduler::PACE_FAST), chip(&board, model, hz),
		  stop(board.scheduler(), this), stopped(false) { }

	virtual void expired(Sim::Timer *t) { stopped = true; }

	/* Run everything due up to t, included */
	void run_to(Sim::time_ps_t t)
	{
		stopped = false;
		stop.start(t);
		while (!stopped)
			board.poll();
	}

	void run_for(Sim::time_ps_t d) { run_to(board.now() + d); }

	PioSim *pio() { return chip.pio(0); }

	/* The board's side of a pad: what drives it from outside */
	void set_input(unsigned int pin, bool level)
	{
		if (!inputs[pin])
			inputs[pin].reset(new Sim::Pin(Sim::gpio_net(pin), "input"));
		inputs[pin]->set(level ? Sim::Pin::DRIVE_HIGH : Sim::Pin::DRIVE_LOW);
	}

	/* A pad's level now */
	bool level(unsigned int pin) { return Sim::gpio_net(pin)->get(); }

	/* Load a program and set up a state machine for it, not enabled */
	int load(unsigned int sm, const uint16_t *instr, unsigned int len,
		 unsigned int wrap_target, unsigned int wrap, PioSmConfig *c)
	{
		int offset = pio()->add_program(instr, len, -1);
		CHECK(offset >= 0);
		c->wrap_target = offset + wrap_target;
		c->wrap = offset + wrap;
		pio()->sm_init(sm, offset, c);
		return offset;
	}

	Words drain(unsigned int sm)
	{
		Words w;
		uint32_t v;
		while (pio()->get(sm, &v))
			w.push_back(v);
		return w;
	}

	/* Run for a while, reading the RX FIFO as it fills (it holds 4) */
	Words run_reading(unsigned int sm, Sim::time_ps_t d)
	{
		Words w;
		Sim::time_ps_t end = board.now() + d;
		while (board.now() < end) {
			run_for(Sim::ns(100));
			for (uint32_t v : drain(sm))
				w.push_back(v);
		}
		return w;
	}

	Sim::Board	board;
	SimChip		chip;
	Sim::Timer	stop;
	bool		stopped;
	std::unique_ptr<Sim::Pin> inputs[SimChip::GPIOS];
};

#define LOAD(rig, sm, name, config) \
	(rig).load(sm, name##_program_instructions, \
		   sizeof(name##_program_instructions) / sizeof(uint16_t), \
		   name##_wrap_target, name##_wrap, config)

static const SimChip::Model MODELS[] = { SimChip::RP2040, SimChip::RP2350 };

static uint32_t reverse(uint32_t v)
{
	uint32_t r = 0;
	for (int i = 0; i < 32; i++, v >>= 1)
		r = (r << 1) | (v & 1);
	return r;
}

static void test_set_mov(SimChip::Model m)
{
	Rig r(m);
	PioSmConfig c = PioSim::default_config();
	LOAD(r, 0, t_set_mov, &c);
	r.pio()->sm_set_enabled(0, true);
	CHECK(r.run_reading(0, Sim::us(1)) == Words({ 21, ~21u, reverse(21), 7, 0 }));
}

static void test_jmp(SimChip::Model m)
{
	for (int level = 0; level < 2; level++) {
		Rig r(m);
		PioSmConfig c = PioSim::default_config();
		c.jmp_pin = 3;
		r.set_input(3, level);
		LOAD(r, 0, t_jmp, &c);
		r.pio()->sm_set_enabled(0, true);
		r.run_for(Sim::us(1));
		CHECK(r.drain(0) == Words({ 0xffffffff, 2, 9, (uint32_t)level }));
	}
}

static void test_in(SimChip::Model m)
{
	struct {
		bool	right;
		bool	autopush;
		Words	expect;
	} cases[] = {
		{ true, false, { 0x55500000 } },
		{ false, false, { 0xaaa } },
		/* Every 6 bits, then what is left: nothing */
		{ false, true, { 0x2a, 0x2a, 0 } },
	};

	for (auto &k : cases) {
		Rig r(m);
		PioSmConfig c = PioSim::default_config();
		c.in_shift_right = k.right;
		c.autopush = k.autopush;
		c.push_threshold = 6;
		LOAD(r, 0, t_in, &c);
		r.pio()->sm_set_enabled(0, true);
		r.run_for(Sim::us(1));
		CHECK(r.drain(0) == k.expect);
	}
}

static void test_out(SimChip::Model m)
{
	struct {
		bool	right;
		Words	expect;
	} cases[] = {
		{ true, { 0x8, 0x7, 0x56, 1 } },
		{ false, { 0x1, 0x2, 0x34, 1 } },
	};

	for (auto &k : cases) {
		Rig r(m);
		PioSmConfig c = PioSim::default_config();
		c.out_shift_right = k.right;
		LOAD(r, 0, t_out, &c);
		r.pio()->put(0, 0x12345678);
		r.pio()->sm_set_enabled(0, true);
		r.run_for(Sim::us(1));
		CHECK(r.drain(0) == k.expect);
	}
}

static void test_autopull(SimChip::Model m)
{
	/* One board at a time: each rig in its own scope */
	{
	Rig r(m);
	/* Refilled once all 32 bits are out */
	PioSmConfig c = PioSim::default_config();
	c.autopull = true;
	c.pull_threshold = 32;
	LOAD(r, 0, t_autopull, &c);
	r.pio()->put(0, 0x44332211);
	r.pio()->put(0, 0x88776655);
	r.pio()->sm_set_enabled(0, true);
	CHECK(r.run_reading(0, Sim::us(1)) ==
	      Words({ 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 }));
	}

	/* A threshold of 8: one byte of each word, the rest dropped */
	Rig r2(m);
	PioSmConfig c = PioSim::default_config();
	c.autopull = true;
	c.pull_threshold = 8;
	LOAD(r2, 0, t_autopull, &c);
	r2.pio()->put(0, 0x44332211);
	r2.pio()->put(0, 0x88776655);
	r2.pio()->sm_set_enabled(0, true);
	CHECK(r2.run_reading(0, Sim::us(1)) == Words({ 0x11, 0x55 }));
}

static void test_pull_noblock(SimChip::Model m)
{
	Rig r(m);
	PioSmConfig c = PioSim::default_config();
	LOAD(r, 0, t_pull_noblock, &c);
	r.pio()->sm_set_enabled(0, true);
	r.run_for(Sim::us(1));
	CHECK(r.drain(0) == Words({ 13 }));
}

/* Writes down the pads' changes, in system cycles: a model watching
 * them (from low, as the pads start)
 */
struct PadLog : public Sim::Model {
	struct Change {
		unsigned int	pin;
		bool		level;
		uint64_t	cycle;

		bool operator == (const Change &o) const
			{ return pin == o.pin && level == o.level && cycle == o.cycle; }
	};

	PadLog(SimChip *chip) : Sim::Model(chip->board()), m_chip(chip) { }

	void watch(unsigned int pin)
	{
		m_pins.emplace_back(new Sim::Pin(Sim::gpio_net(pin), "log", Sim::Pin::HIZ, this));
		m_nums.push_back(pin);
		m_last.push_back(false);
	}

	virtual void tick(unsigned int reasons)
	{
		for (unsigned int i = 0; i < m_pins.size(); i++) {
			bool level = m_pins[i]->high();
			if (level == m_last[i])
				continue;
			m_last[i] = level;
			m_log.push_back({ m_nums[i], level, m_chip->cycle_at(board()->now()) });
		}
	}

	SimChip *		m_chip;
	std::vector<std::unique_ptr<Sim::Pin>> m_pins;
	std::vector<unsigned int> m_nums;
	std::vector<bool>	m_last;
	std::vector<Change>	m_log;
};

static void test_pins(SimChip::Model m)
{
	/* The divider: whole, then 2.5 (cycles 0, 2, 5, 7, 10, 12, 15...) */
	struct {
		uint32_t	div_int;
		uint8_t		div_frac;
		uint64_t	at[3];	/* the cycles of instructions 0, 4 and 6 */
	} cases[] = {
		{ 1, 0, { 0, 4, 6 } },
		{ 2, 128, { 0, 10, 15 } },
	};

	for (auto &k : cases) {
		Rig r(m);
		PadLog log(&r.chip);
		PioSmConfig c = PioSim::default_config();
		c.clkdiv_int = k.div_int;
		c.clkdiv_frac = k.div_frac;
		c.set_base = 0;
		c.set_count = 1;
		c.sideset_count = 2;
		c.sideset_opt = true;
		c.sideset_base = 1;
		LOAD(r, 0, t_pins, &c);
		for (unsigned int pin = 0; pin < 2; pin++) {
			r.pio()->gpio_init(pin);
			log.watch(pin);
		}
		r.pio()->sm_set_pindirs(0, 0, 2, true);

		r.run_to(Sim::us(1));
		uint64_t c0 = r.chip.cycle_at(r.board.now());
		r.pio()->sm_set_enabled(0, true);
		r.run_for(Sim::us(1));

		/* The pads change a cycle after the write */
		std::vector<PadLog::Change> expect = {
			{ 0, true, c0 + k.at[0] + 1 },
			{ 0, false, c0 + k.at[1] + 1 },
			{ 1, true, c0 + k.at[1] + 1 },
			{ 1, false, c0 + k.at[2] + 1 },
		};
		CHECK(log.m_log == expect);
	}
}

static void test_out_pins(SimChip::Model m)
{
	Rig r(m);
	PioSmConfig c = PioSim::default_config();
	c.out_base = 0;
	c.out_count = 4;
	LOAD(r, 0, t_out_pins, &c);
	for (unsigned int pin = 0; pin < 4; pin++)
		r.pio()->gpio_init(pin);
	r.set_input(3, true);

	/* Pins 1 and 2 driven, 1 and 3 high */
	r.pio()->put(0, 0xa6);
	r.pio()->sm_set_enabled(0, true);
	r.run_for(Sim::us(1));
	CHECK(!r.level(0) && r.level(1) && !r.level(2));
	/* Not driven: the input's level */
	CHECK(r.level(3));
}

/* Sets a pad's input level at a set time */
struct Stimulus : public Sim::Timer::Client {
	Stimulus(Rig *rig, unsigned int pin, bool level, Sim::time_ps_t at)
		: m_rig(rig), m_pin(pin), m_level(level), m_timer(rig->board.scheduler(), this)
		{ m_timer.start(at); }

	virtual void expired(Sim::Timer *t) { m_rig->set_input(m_pin, m_level); }

	Rig *		m_rig;
	unsigned int	m_pin;
	bool		m_level;
	Sim::Timer	m_timer;
};

static void test_wait_pin(SimChip::Model m)
{
	/* One board at a time: each rig in its own scope */
	{
	Rig r(m);
	PioSmConfig c = PioSim::default_config();
	c.in_base = 3;
	c.autopush = true;
	c.push_threshold = 32;
	LOAD(r, 0, t_wait_pin, &c);
	r.pio()->sm_set_enabled(0, true);

	/* The input changes on a cycle's edge, which counts as just after
	 * it: the synchronizer shows it from the next edge plus 2 cycles,
	 * when the WAIT completes; IN pushes on the next.
	 */
	uint64_t up = r.chip.cycle_at(Sim::us(10));
	uint64_t down = r.chip.cycle_at(Sim::us(20));
	Stimulus s1(&r, 4, true, r.chip.cycle_time(up));
	Stimulus s2(&r, 4, false, r.chip.cycle_time(down));

	r.run_to(r.chip.cycle_time(up + 3));
	CHECK(r.pio()->rx_empty(0));
	r.run_to(r.chip.cycle_time(up + 4));
	CHECK(r.pio()->rx_level(0) == 1);

	r.run_to(r.chip.cycle_time(down + 3));
	CHECK(r.pio()->rx_level(0) == 1);
	r.run_to(r.chip.cycle_time(down + 4));
	CHECK(r.pio()->rx_level(0) == 2);
	}

	/* Between edges: seen from the next edge plus 2 cycles */
	Rig r2(m);
	PioSmConfig c = PioSim::default_config();
	c.in_base = 3;
	c.autopush = true;
	c.push_threshold = 32;
	LOAD(r2, 0, t_wait_pin, &c);
	r2.pio()->sm_set_enabled(0, true);
	uint64_t up = r2.chip.cycle_at(Sim::us(10));
	Stimulus s3(&r2, 4, true, r2.chip.cycle_time(up) - Sim::ns(1));
	r2.run_to(r2.chip.cycle_time(up + 2));
	CHECK(r2.pio()->rx_empty(0));
	r2.run_to(r2.chip.cycle_time(up + 3));
	CHECK(r2.pio()->rx_level(0) == 1);
}

static void test_irq(SimChip::Model m)
{
	/* One board at a time: each rig in its own scope */
	{
	Rig r(m);
	PioSmConfig c = PioSim::default_config();
	LOAD(r, 0, t_irq_waiter, &c);
	c = PioSim::default_config();
	LOAD(r, 1, t_irq_setter, &c);
	r.pio()->sm_set_enabled(1, true);
	r.pio()->sm_set_enabled(0, true);
	r.run_for(Sim::us(1));
	CHECK(r.drain(0) == Words({ 1 }));
	CHECK(r.drain(1) == Words({ 5 }));
	}

	/* REL from SM 2: flag 1 + 2 = 3, which SM 0 waits for */
	Rig r2(m);
	PioSmConfig c = PioSim::default_config();
	LOAD(r2, 0, t_irq_waiter, &c);
	c = PioSim::default_config();
	LOAD(r2, 2, t_irq_rel, &c);
	r2.pio()->sm_set_enabled(0, true);
	r2.run_for(Sim::us(1));
	CHECK(r2.pio()->rx_empty(0));
	r2.pio()->sm_set_enabled(2, true);
	r2.run_for(Sim::us(1));
	CHECK(r2.drain(0) == Words({ 1 }));
}

static void test_exec(SimChip::Model m)
{
	Rig r(m);
	PioSmConfig c = PioSim::default_config();
	LOAD(r, 0, t_exec, &c);
	r.pio()->put(0, 0xe027);	/* set x, 7 */
	r.pio()->put(0, 0xe03e);	/* set x, 30 */
	r.pio()->sm_set_enabled(0, true);
	r.run_for(Sim::us(1));
	CHECK(r.drain(0) == Words({ 7, 30 }));
}

static void test_status(SimChip::Model m)
{
	for (int full = 0; full < 2; full++) {
		Rig r(m);
		PioSmConfig c = PioSim::default_config();
		c.status_sel = PioSmConfig::STATUS_TX;
		c.status_n = 1;
		LOAD(r, 0, t_status, &c);
		if (full)
			r.pio()->put(0, 0);
		r.pio()->sm_set_enabled(0, true);
		r.run_for(Sim::us(1));
		CHECK(r.drain(0) == Words({ full ? 0u : ~0u }));
	}
}

static void test_push_noblock(SimChip::Model m)
{
	for (int join = 0; join < 2; join++) {
		Rig r(m);
		PioSmConfig c = PioSim::default_config();
		if (join)
			c.fifo_join = PioSmConfig::JOIN_RX;
		LOAD(r, 0, t_push_noblock, &c);
		r.pio()->sm_set_enabled(0, true);
		r.run_for(Sim::us(1));
		if (join)
			CHECK(r.drain(0) == Words({ 9, 8, 7, 6, 5, 4, 3, 2 }));
		else
			CHECK(r.drain(0) == Words({ 9, 8, 7, 6 }));
	}
}

/* An OUT finding the OSR empty refills it and stalls: it runs a cycle
 * later. In between OUTs, autopull refills it on any cycle.
 */
static void test_autopull_timing(SimChip::Model m)
{
	PioSmConfig c;

	/* One board at a time: each rig in its own scope */
	{
	Rig r(m);
	c = PioSim::default_config();
	c.autopull = true;
	c.pull_threshold = 32;
	LOAD(r, 0, t_autopull, &c);
	r.pio()->put(0, 0x44332211);
	r.run_to(Sim::us(1));
	uint64_t c0 = r.chip.cycle_at(r.board.now());
	r.pio()->sm_set_enabled(0, true);

	/* 0: refill and stall, 1: OUT, 2: MOV, 3: PUSH */
	r.run_to(r.chip.cycle_time(c0 + 2));
	CHECK(r.pio()->rx_empty(0));
	r.run_to(r.chip.cycle_time(c0 + 3));
	CHECK(r.pio()->rx_level(0) == 1);
	}

	for (int data = 0; data < 2; data++) {
		Rig r2(m);
		c = PioSim::default_config();
		c.autopull = true;
		c.pull_threshold = 32;
		LOAD(r2, 0, t_autopull_bg, &c);
		if (data)
			r2.pio()->put(0, 0x12345678);
		r2.pio()->sm_set_enabled(0, true);
		r2.run_for(Sim::us(1));
		CHECK(r2.drain(0) == Words({ (uint32_t)data }));
	}
}

static void test_side_prio(SimChip::Model m)
{
	Rig r(m);
	PioSmConfig c = PioSim::default_config();
	c.set_base = 0;
	c.set_count = 1;
	c.sideset_count = 2;
	c.sideset_opt = true;
	c.sideset_base = 0;
	LOAD(r, 0, t_side_prio, &c);
	r.pio()->gpio_init(0);
	r.pio()->sm_set_pindirs(0, 0, 1, true);
	r.pio()->sm_set_enabled(0, true);
	r.run_for(Sim::us(1));
	CHECK(r.level(0));
}

static void test_loopback(SimChip::Model m)
{
	Rig r(m);
	PioSmConfig c = PioSim::default_config();
	c.set_base = 0;
	c.set_count = 1;
	c.in_base = 0;
	c.in_shift_right = false;
	LOAD(r, 0, t_loopback, &c);
	r.pio()->gpio_init(0);
	r.pio()->sm_set_pindirs(0, 0, 1, true);
	r.pio()->sm_set_enabled(0, true);
	r.run_for(Sim::us(1));
	/* Low, low, low, then high: the 4th cycle after the SET */
	CHECK(r.drain(0) == Words({ 1 }));
}

/* An instruction the emulator refuses stops the simulation */
static void test_bad(SimChip::Model m)
{
	static const uint16_t bad[] = {
		0x2060,		/* WAIT JMPPIN: version 1 */
		0x4080,		/* IN from a reserved source */
		0x8010,		/* MOV RXFIFO: version 1 */
		0xa060,		/* MOV PINDIRS: version 1 */
		0xc008,		/* IRQ PREV: version 1 */
		0xa019,		/* MOV with the reserved operation */
	};

	for (uint16_t instr : bad) {
		pid_t pid = fork();
		if (pid == 0) {
			/* The message isn't wanted here */
			if (!freopen("/dev/null", "w", stderr))
				_exit(1);
			Rig r(m);
			PioSmConfig c = PioSim::default_config();
			r.load(0, &instr, 1, 0, 0, &c);
			r.pio()->sm_set_enabled(0, true);
			r.run_for(Sim::us(1));
			_exit(0);
		}
		int status = 0;
		waitpid(pid, &status, 0);
		CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
	}
}

/*
 * The block's interrupt lines, to core 0 here (the test's thread, which
 * polls the board): an InterruptPio, its handler run after the instant
 */
struct Got {
	Sim::time_ps_t	at;
	uint32_t	value;
	bool operator==(const Got &o) const { return at == o.at && value == o.value; }
};
static Rig *g_rig;
static std::vector<Got> g_got;

/* Reads one word per call: called again while the FIFO isn't empty */
static void rx_handler(void *ctx, int id)
{
	g_got.push_back({ g_rig->board.now(), Tdl::Pio::sm_get(PIO0, 0) });
}

static Tdl::InterruptPio *attach_rx_handler(Rig *r)
{
	g_rig = r;
	g_got.clear();
	Tdl::Pio::set_irq_source(PIO0, 0, Tdl::Pio::src_rx_not_empty(0), true);
	Tdl::InterruptPio *irq = new Tdl::InterruptPio(PIO0, 0);
	irq->set_callback(rx_handler, nullptr, 0);
	irq->enable();
	return irq;
}

static void test_cpu_irq(SimChip::Model m)
{
	/* At the instant of the push */
	{
		Rig r(m);
		PioSmConfig c = PioSim::default_config();
		LOAD(r, 0, t_cpu_irq, &c);
		std::unique_ptr<Tdl::InterruptPio> irq(attach_rx_handler(&r));
		r.pio()->sm_set_enabled(0, true);
		r.run_for(Sim::us(1));
		CHECK(g_got == std::vector<Got>({ { r.chip.cycle_time(11), 21 } }));
		irq->disable();
	}

	/* Masked: at the unmasking, then again while the FIFO isn't
	 * empty (each word read raises it again), all at that instant. The
	 * fifth word, which stalled on the full FIFO, comes after, on its
	 * own.
	 */
	{
		Rig r(m);
		PioSmConfig c = PioSim::default_config();
		LOAD(r, 0, t_set_mov, &c);
		std::unique_ptr<Tdl::InterruptPio> irq(attach_rx_handler(&r));
		Tdl::Core::irq_state_t state = Tdl::Core::mask();
		r.pio()->sm_set_enabled(0, true);
		r.run_for(Sim::us(1));
		CHECK(g_got.empty());
		Tdl::Core::unmask(state);
		CHECK(g_got.size() == 4);
		r.run_for(Sim::us(1));
		CHECK(g_got.size() == 5);
		if (g_got.size() == 5) {
			uint32_t want[] = { 21, ~21u, reverse(21), 7, 0 };
			for (unsigned int i = 0; i < 5; i++) {
				CHECK(g_got[i].value == want[i]);
				CHECK((g_got[i].at == Sim::us(1)) == (i < 4));
			}
		}
		irq->disable();
	}

	/* A source or a line not enabled: nothing */
	{
		Rig r(m);
		PioSmConfig c = PioSim::default_config();
		LOAD(r, 0, t_cpu_irq, &c);
		std::unique_ptr<Tdl::InterruptPio> irq(attach_rx_handler(&r));
		Tdl::Pio::set_irq_source(PIO0, 0, Tdl::Pio::src_rx_not_empty(0), false);
		Tdl::Pio::set_irq_source(PIO0, 1, Tdl::Pio::src_rx_not_empty(0), true);
		r.pio()->sm_set_enabled(0, true);
		r.run_for(Sim::us(1));
		CHECK(g_got.empty());
		CHECK(!r.pio()->rx_empty(0));
		irq->disable();
	}
}

/*
 * Forced instructions (pio_sm_exec()), restart, clearing the FIFOs
 */
static void test_force(SimChip::Model m)
{
	/* Stalled on a WAIT: the forced SET runs, then the WAIT again */
	{
		Rig r(m);
		PioSmConfig c = PioSim::default_config();
		LOAD(r, 0, t_force, &c);
		r.pio()->sm_set_enabled(0, true);
		r.run_for(Sim::us(1));
		Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_set(Tdl::Pio::SET_X, 9));
		r.run_for(Sim::us(1));
		CHECK(r.pio()->rx_empty(0));
		Stimulus hi(&r, 4, true, r.board.now());
		r.run_for(Sim::us(1));
		CHECK(r.drain(0) == Words({ 9 }));
	}

	/* A forced JMP: the state machine goes on from there */
	{
		Rig r(m);
		PioSmConfig c = PioSim::default_config();
		int offset = LOAD(r, 0, t_force, &c);
		r.pio()->sm_set_enabled(0, true);
		r.run_for(Sim::us(1));
		Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_jmp(offset + t_force_offset_got));
		r.run_for(Sim::us(1));
		/* Past the WAIT, GPIO 4 still low */
		CHECK(r.drain(0) == Words({ 0 }));
	}

	/* Enabled, on a slow clock (16 us a cycle): back to back, all at once,
	 * their delays ignored, and the program's WAIT goes on
	 */
	{
		Rig r(m);
		PioSmConfig c = PioSim::default_config();
		Tdl::Pio::config_clkdiv(&c, (float)Tdl::Pio::sys_clk_hz() / 62500);
		LOAD(r, 0, t_force, &c);
		r.pio()->sm_set_enabled(0, true);
		r.run_for(Sim::us(40));
		Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_mov_not(Tdl::Pio::MOV_OSR, Tdl::Pio::MOVS_NULL) | 31 << 8);
		Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_out(Tdl::Pio::OUT_NULL, 23) | 31 << 8);
		Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_mov(Tdl::Pio::MOV_ISR, Tdl::Pio::MOVS_OSR));
		Tdl::Pio::sm_exec(PIO0, 0, 0x8000);		/* push noblock */
		CHECK(r.drain(0) == Words({ 0x1ff }));
		Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_set(Tdl::Pio::SET_X, 7) | 31 << 8);
		Stimulus hi(&r, 4, true, r.board.now());
		r.run_for(Sim::us(40));
		CHECK(r.drain(0) == Words({ 7 }));
	}

	/* Disabled: at once. A limit, as the ADB line driver loads it:
	 * OSR = ~0, then shifted right 16
	 */
	{
		Rig r(m);
		Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_mov_not(Tdl::Pio::MOV_OSR, Tdl::Pio::MOVS_NULL));
		Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_out(Tdl::Pio::OUT_NULL, 16));
		Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_mov_not(Tdl::Pio::MOV_ISR, Tdl::Pio::MOVS_OSR));
		Tdl::Pio::sm_exec(PIO0, 0, 0x8000);		/* push noblock */
		CHECK(r.drain(0) == Words({ ~0x0000ffffu }));

		/* Restart: the ISR and its count cleared */
		Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_set(Tdl::Pio::SET_X, 5));
		Tdl::Pio::sm_exec(PIO0, 0, 0x4023);		/* in x, 3 */
		Tdl::Pio::sm_restart(PIO0, 0);
		Tdl::Pio::sm_exec(PIO0, 0, 0x8000);
		CHECK(r.drain(0) == Words({ 0 }));

		/* Clearing the FIFOs */
		Tdl::Pio::sm_put(PIO0, 0, 1);
		Tdl::Pio::sm_put(PIO0, 0, 2);
		Tdl::Pio::sm_exec(PIO0, 0, 0x8000);
		CHECK(r.pio()->tx_level(0) == 2 && r.pio()->rx_level(0) == 1);
		Tdl::Pio::sm_clear_fifos(PIO0, 0);
		CHECK(r.pio()->tx_level(0) == 0 && r.pio()->rx_level(0) == 0);
	}
}

/*
 * A forced instruction takes the state machine's cycle when it runs on
 * it, as on an RP2350: two state machines count their cycles from the
 * same one, and one gets forced NOPs, at phases 37 ns apart. It loses
 * them all at divider 1, about half at 2, about a 60th at 60.
 */
static void test_force_cycles(SimChip::Model m)
{
	static const struct { unsigned int div, nops, min, max; } k[] = {
		{ 1, 200, 200, 200 }, { 2, 200, 70, 130 }, { 60, 600, 4, 16 },
	};

	for (auto &t : k) {
		Rig r(m);
		PioSmConfig c = PioSim::default_config();
		c.clkdiv_int = t.div;
		for (unsigned int sm = 0; sm < 2; sm++) {
			r.load(sm, t_count_program_instructions,
			       sizeof(t_count_program_instructions) / sizeof(uint16_t),
			       t_count_wrap_target, t_count_wrap, &c);
			Tdl::Pio::sm_exec(PIO0, sm, Tdl::Pio::encode_mov_not(Tdl::Pio::MOV_X, Tdl::Pio::MOVS_NULL));
		}
		r.pio()->sm_set_enabled(0, true);
		r.pio()->sm_set_enabled(1, true);
		for (unsigned int i = 0; i < t.nops; i++) {
			r.run_for(Sim::ns(37));
			Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_mov(Tdl::Pio::MOV_Y, Tdl::Pio::MOVS_Y));
		}
		r.run_for(Sim::ns(37));
		r.pio()->sm_set_enabled(0, false);
		r.pio()->sm_set_enabled(1, false);
		for (unsigned int sm = 0; sm < 2; sm++) {
			Tdl::Pio::sm_exec(PIO0, sm, Tdl::Pio::encode_mov(Tdl::Pio::MOV_ISR, Tdl::Pio::MOVS_X));
			Tdl::Pio::sm_exec(PIO0, sm, 0x8000);		/* push noblock */
		}
		Words x0 = r.drain(0), x1 = r.drain(1);
		CHECK(x0.size() == 1 && x1.size() == 1);
		if (x0.size() != 1 || x1.size() != 1)
			continue;
		uint32_t lost = x0[0] - x1[0];
		if (getenv("SHOW_TIMES"))
			printf("  divider %u: %u nops took %u cycles\n", t.div, t.nops, lost);
		CHECK(lost >= t.min && lost <= t.max);
	}
}

/*
 * The timer: simulated time (its alarms are TDL's timers, tested there)
 */
static void test_alarm(SimChip::Model m)
{
	Rig r(m);

	r.run_for(Sim::ns(1500));
	CHECK(Tdl::timer_now_us() == 1);
}

/* The random numbers: the same from the same seed */
static void test_rand(SimChip::Model m)
{
	uint32_t a[4], b[4];
	{
		Rig r1(m);
		r1.chip.seed_rand(42);
		for (uint32_t &v : a)
			v = Tdl::rand32();
	}
	{
		Rig r2(m);
		r2.chip.seed_rand(42);
		for (uint32_t &v : b)
			v = Tdl::rand32();
	}
	CHECK(std::equal(a, a + 4, b) && a[0] != a[1]);
}

#define ADB_RX_PIN	5
#define ADB_TX_PIN	6

/*
 * The board's wiring to the ADB line: the transmit pin high pulls the
 * line low, and the receive pin follows the line, whoever pulls it
 */
struct OtherPort : public AdbBus::Port {
	OtherPort(AdbBus *bus) : AdbBus::Port(bus, "other") { }
	~OtherPort() { }
};

static void test_adb_wiring(SimChip::Model m)
{
	Rig r(m);
	AdbBus bus(r.board.scheduler());
	OtherPort other(&bus);
	AdbPioPort port(&bus, "talkbox", ADB_RX_PIN, ADB_TX_PIN);
	CHECK(r.level(ADB_RX_PIN));

	PioSmConfig c = PioSim::default_config();
	Tdl::Pio::config_set_pins(&c, ADB_TX_PIN, 1);
	Tdl::Pio::gpio_init(PIO0, ADB_TX_PIN);
	Tdl::Pio::sm_set_pindirs(PIO0, 0, ADB_TX_PIN, 1, true);
	Tdl::Pio::sm_init(PIO0, 0, 0, &c);

	/* Driven: from the next system cycle (8 or 6.7 ns) */
	Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_set(Tdl::Pio::SET_PINS, 1));
	CHECK(bus.level());
	r.run_for(Sim::ns(20));
	CHECK(!bus.level() && port.pulling());
	CHECK(!r.level(ADB_RX_PIN));
	Tdl::Pio::sm_exec(PIO0, 0, Tdl::Pio::encode_set(Tdl::Pio::SET_PINS, 0));
	r.run_for(Sim::ns(20));
	CHECK(bus.level() && !port.pulling());
	CHECK(r.level(ADB_RX_PIN));

	/* Someone else */
	other.pull(true);
	CHECK(!r.level(ADB_RX_PIN));
	other.pull(false);
	CHECK(r.level(ADB_RX_PIN));
}

int main()
{
	/* What run() would do: this thread is core 0 */
	Tdl::Core::boot();
	for (SimChip::Model m : MODELS) {
		test_set_mov(m);
		test_jmp(m);
		test_in(m);
		test_out(m);
		test_autopull(m);
		test_pull_noblock(m);
		test_pins(m);
		test_out_pins(m);
		test_wait_pin(m);
		test_irq(m);
		test_exec(m);
		test_status(m);
		test_push_noblock(m);
		test_autopull_timing(m);
		test_side_prio(m);
		test_loopback(m);
		test_bad(m);
		test_cpu_irq(m);
		test_force(m);
		test_force_cycles(m);
		test_alarm(m);
		test_rand(m);
		test_adb_wiring(m);
	}
	return test_result();
}
