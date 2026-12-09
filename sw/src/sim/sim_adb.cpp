/*
 * ADB in the simulator: core 1 on its own thread, which also runs the
 * board (tdl_sim_board.h), paced to the wall clock: a simulated chip, and
 * the ADB line with a Mac on it, and a LocalTalk cable with nothing on it.
 *
 * The Mac is a controller model and Mac OS's ADB Manager: TALKBOX_MAC
 * picks it (spec, egret or se; egret by default). It prints on the
 * terminal, "[mac]" lines with the simulated time, what it sends ("send:"),
 * what it gets back ("recv:") and what it does.
 *
 * The terminal is also TalkBox's serial console; Ctrl-] switches it to
 * typing on the Mac through TalkBox's keyboard, and back (sim_init.cpp):
 * each character is a key down and up, with Shift or Control around it
 * if needed.
 *
 * The window's ADB button captures the keyboard and mouse: they go to
 * the Mac through TalkBox's keyboard and mouse, keys held as they are,
 * until Ctrl+Alt+G (the title says it).
 *
 * The LocalTalk Engine runs from core 1's loop, as on the board, on both
 * pairs with TalkBox's line drivers. No Mac is on the cable, so the Engine
 * stays idle and drops what it is given to send, as the board does with
 * the cable unplugged: the LToUDP bridge's frames from Wi-Fi then go
 * nowhere, and their Skbs come back.
 */
#include <atomic>
#include <chrono>
#include <deque>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include "tdl_core.h"
#include "tdl_poll.h"
#include "tdl_sim_sdl.h"

#include "tdl_rp2040_sim.h"
#include "tdl_sim_board.h"

#include "sim.h"
#include "adb_bus.h"
#include "adb_pio_port.h"
#include "adb_controller.h"
#include "adb_egret.h"
#include "adb_se.h"
#include "adb_manager.h"
#include "lt_pair.h"
#include "lt_driver.h"
#include "net/localtalk/engine.h"

#include "init.h"
#include "hid_manager.h"
#include "core1.h"
#include "core1_guard.h"

/* The board: GP5 reads the line, GP6 pulls it low */
#define ADB_RX_PIN	5
#define ADB_TX_PIN	6

/* The board: GP0 drives the LocalTalk data, GP1 and GP2 enable pair A's
 * and pair B's drivers, GP3 and GP4 read the pairs
 */
#define LT_TXD_PIN	0
#define LT_RXA_PIN	3
#define LT_RXB_PIN	4

/* The Mac starts after TalkBox */
#define MAC_START	Sim::ms(500)

/* ADB key codes (the Apple Extended Keyboard's) */
enum {
	K_RETURN = 0x24, K_TAB = 0x30, K_SPACE = 0x31, K_DELETE = 0x33, K_ESCAPE = 0x35,
	K_CONTROL = 0x36, K_COMMAND = 0x37, K_SHIFT = 0x38, K_CAPS = 0x39, K_OPTION = 0x3a,
	K_LEFT = 0x3b, K_RIGHT = 0x3c, K_DOWN = 0x3d, K_UP = 0x3e,
};

/* US layout: each code's character, for the Mac's lines */
static const char *const KEYS = "asdfhgzxcv\0bqweryt123465=97-80]ou[ip\0lj'k;\\,/nm.\0 `";
#define KEYS_LEN	0x33

static const char *key_name(unsigned int code)
{
	static char buf[4];

	switch (code) {
	case K_RETURN:	return "Return";
	case K_TAB:	return "Tab";
	case K_SPACE:	return "Space";
	case K_DELETE:	return "Delete";
	case K_ESCAPE:	return "Escape";
	case K_CONTROL:	return "Control";
	case K_COMMAND:	return "Command";
	case K_SHIFT:	return "Shift";
	case K_CAPS:	return "Caps Lock";
	case K_OPTION:	return "Option";
	case K_LEFT:	return "Left";
	case K_RIGHT:	return "Right";
	case K_DOWN:	return "Down";
	case K_UP:	return "Up";
	}
	if (code < KEYS_LEN && KEYS[code]) {
		buf[0] = KEYS[code];
		buf[1] = 0;
		return buf;
	}
	snprintf(buf, sizeof(buf), "$%02x", code);
	return buf;
}

/* The world around TalkBox, and the Mac's printing */
struct SimAdb : public AdbManager::Listener, public Sim::Timer::Client {
	enum Mac { MAC_SPEC, MAC_EGRET, MAC_SE };

	SimAdb(Mac m)
		: board(Sim::Board::get()), chip(board, Sim::Rp2040::RP2350),
		  bus(board->scheduler()),
		  port(&bus, "talkbox", ADB_RX_PIN, ADB_TX_PIN),
		  ctl(m == MAC_EGRET ? (AdbController *)new EgretController(&bus, "mac") :
		      m == MAC_SE ? (AdbController *)new SeController(&bus, "mac") :
		      (AdbController *)new SpecController(&bus, "mac")),
		  mac(board->scheduler(), ctl.get(), this,
		      m == MAC_SE ? AdbManager::SE_ROM : AdbManager::DOCUMENTED),
		  boot(board->scheduler(), this),
		  lt_a(LT_RXA_PIN), lt_b(LT_RXB_PIN),
		  lt_drv_a(board, LT_TXD_PIN, LT_TXD_PIN + 1, &lt_a),
		  lt_drv_b(board, LT_TXD_PIN, LT_TXD_PIN + 2, &lt_b)
	{
		boot.start(MAC_START);
	}

	/* The Mac starts: a reset, address resolution, autopoll */
	virtual void expired(Sim::Timer *t) { mac.start(); }

	/* What it sends ("send:"), gets back ("recv:"), or does */
	void print(AdbManager::Listener::Kind kind, const char *what)
	{
		printf("[mac] %10.3f ms  %s%s\n", board->now() / 1e9,
		       kind == SENDS ? "send: " : kind == GETS ? "recv: " : "", what);
	}

	virtual void log(AdbManager *m, Kind kind, const char *line) { print(kind, line); }

	/* Autopoll's data, by what was found at the address */
	virtual void data(AdbManager *m, unsigned int addr, const uint8_t *d, unsigned int len)
	{
		char line[160];
		size_t at = 0;
		unsigned int orig = mac.device(addr)->orig;
		bool srq = ctl->host()->last_result()->srq;

		if (orig == 2 && len == 2) {
			at += snprintf(line, sizeof(line), "keyboard at %u:", addr);
			for (unsigned int i = 0; i < 2; i++)
				if (d[i] != 0xff)
					at += snprintf(line + at, sizeof(line) - at, " %s %s",
						       key_name(d[i] & 0x7f), d[i] & 0x80 ? "up" : "down");
		} else if (orig == 3 && len == 2) {
			at += snprintf(line, sizeof(line), "mouse at %u: dx %d, dy %d, button %s",
				       addr, (int8_t)(d[1] << 1) >> 1, (int8_t)(d[0] << 1) >> 1,
				       d[0] & 0x80 ? "up" : "down");
		} else {
			at += snprintf(line, sizeof(line), "device at %u:", addr);
			for (unsigned int i = 0; i < len; i++)
				at += snprintf(line + at, sizeof(line) - at, " %02x", d[i]);
		}
		if (srq)
			snprintf(line + at, sizeof(line) - at, " (SRQ)");
		print(GETS, line);
	}

	/* Tdl::run()'s */
	Sim::Board *	board;
	Sim::Rp2040	chip;
	AdbBus		bus;
	AdbPioPort	port;
	std::unique_ptr<AdbController> ctl;
	AdbManager	mac;
	Sim::Timer	boot;
	LtPair		lt_a, lt_b;
	LtDriver	lt_drv_a, lt_drv_b;
};

static Core1 *s_core1;

/* Core 1's thread: stopped for the bomb (core1_stop()), and stopped */
static std::atomic<bool> s_core1_stop;
static std::atomic<bool> s_core1_stopped;

/* Core 1's thread (Tdl::Core::start_secondary()) */
static void core1_main(void *ctx)
{
	Core1 *core1 = (Core1 *)ctx;

	static const Lt::Engine::Pins lt_pins = { LT_RXA_PIN, LT_RXB_PIN, LT_TXD_PIN };

	core1->start(ADB_RX_PIN, ADB_TX_PIN);
	Lt::engine()->start(&core1->loop, &lt_pins);
	core1_guard_start();
	while (!s_core1_stop.load(std::memory_order_acquire))
		core1->loop.poll();
	s_core1_stopped.store(true, std::memory_order_release);
	for (;;)
		std::this_thread::sleep_for(std::chrono::hours(1));
}

Core1 *core1_launch(void)
{
	const char *name = getenv("TALKBOX_MAC");
	SimAdb::Mac m = SimAdb::MAC_EGRET;

	if (name && !strcmp(name, "spec"))
		m = SimAdb::MAC_SPEC;
	else if (name && !strcmp(name, "se"))
		m = SimAdb::MAC_SE;

	printf("[sim] ADB: %s Mac on the line (TALKBOX_MAC: spec, egret or se). "
	       "Ctrl-] switches the terminal between TalkBox's console and typing "
	       "on the Mac; the window's ADB button gives it the keyboard and mouse "
	       "(" TDL_SIM_RELEASE_KEYS " to release).\n",
	       m == SimAdb::MAC_SPEC ? "a spec" : m == SimAdb::MAC_SE ? "an SE" : "an Egret");

	SimAdb *world = new SimAdb(m);
	Core1 *core1 = new Core1();
	s_core1 = core1;
	/* The board runs on core 1's thread, from its loop */
	world->board->attach(&core1->loop);

	Tdl::Core::start_secondary(1, core1_main, core1);
	return core1;
}

/* Core 1's thread stops at its next poll; the simulated world, which it
 * runs, with it. If it is stuck (stopped by a fault), it is given a
 * moment only.
 */
#define CORE1_STOP_WAIT_MS	100

void core1_stop(void)
{
	s_core1_stop.store(true, std::memory_order_release);
	for (unsigned int i = 0; i < CORE1_STOP_WAIT_MS; i++) {
		if (s_core1_stopped.load(std::memory_order_acquire))
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	s_core1->line.stop();
}

/*
 * The window's captured keyboard and mouse, and the terminal's typing, as
 * one HID device, a keyboard and a mouse (hid_device.h), from core 0's
 * loop. What its FIFO can't take yet waits here, in order.
 */
class SimHidDevice : public HidDevice {
public:
	SimHidDevice() : HidDevice(BUS_SIM) { }
};

static HidDevice *s_hid;	/* claimed at sim_adb_hid() */
static std::deque<HidEvent> s_waiting;

static void hid_flush(void)
{
	while (!s_waiting.empty() && s_hid->queue_raw_event(s_waiting.front()))
		s_waiting.pop_front();
}

static void hid_key(unsigned int usage, bool down)
{
	s_waiting.push_back(HidEvent::key(usage, down));
}

static void hid_button(unsigned int button, bool down)
{
	s_waiting.push_back(HidEvent::button(button, down));
}

static void hid_motion(int dx, int dy)
{
	s_waiting.push_back(HidEvent::motion(dx, dy));
}

/* The window's input: queued on the SDL thread, taken on core 0's loop
 * (they are HID usages already)
 */
class SimInput : public Tdl::Poller {
public:
	SimInput() : m_fx(0), m_fy(0), m_button(false)
	{
		Tdl::Sim::set_input_handler(input, this);
	}

	virtual void poll()
	{
		std::vector<Tdl::Sim::Input> q;
		{
			std::lock_guard<std::mutex> l(m_lock);
			q.swap(m_queue);
		}
		for (const Tdl::Sim::Input &in : q)
			handle(&in);
		mouse();
		hid_flush();
	}

private:
	static void input(const Tdl::Sim::Input *in, void *ctx)
	{
		SimInput *me = (SimInput *)ctx;
		std::lock_guard<std::mutex> l(me->m_lock);
		me->m_queue.push_back(*in);
	}

	void handle(const Tdl::Sim::Input *in)
	{
		switch (in->kind) {
		case Tdl::Sim::Input::CAPTURE:
			printf("[sim] keyboard and mouse %s\n", in->on ?
			       "to the Mac, " TDL_SIM_RELEASE_KEYS " to release" : "released");
			if (in->on)
				break;
			/* Nothing left held */
			for (unsigned int usage : m_held)
				hid_key(usage, false);
			m_held.clear();
			if (m_button) {
				m_button = false;
				hid_button(1, false);
			}
			break;
		case Tdl::Sim::Input::KEY:
			if (in->on && m_held.insert(in->code).second)
				hid_key(in->code, true);
			else if (!in->on && m_held.erase(in->code))
				hid_key(in->code, false);
			break;
		case Tdl::Sim::Input::MOTION:
			m_fx += in->dx;
			m_fy += in->dy;
			break;
		case Tdl::Sim::Input::BUTTON:
			if (in->code == 1 && in->on != m_button) {
				m_button = in->on;
				hid_button(1, m_button);
			}
			break;
		}
	}

	/* The motion in whole pixels; the fractions wait */
	void mouse()
	{
		int dx = (int)m_fx, dy = (int)m_fy;

		m_fx -= dx;
		m_fy -= dy;
		if (dx || dy)
			hid_motion(dx, dy);
	}

	std::mutex	m_lock;
	std::vector<Tdl::Sim::Input> m_queue;
	std::set<unsigned int> m_held;
	float		m_fx, m_fy;
	bool		m_button;
};

void sim_adb_hid(void)
{
	s_hid = new SimHidDevice();
	HidManager::add_free(s_hid);
	HidManager::claim(s_hid, HidDevice::ROLE_KEYBOARD | HidDevice::ROLE_MOUSE);
	/* On core 0's loop, the default one */
	(new SimInput())->attach();
}

/* HID keyboard usages typed from the terminal */
enum {
	HID_A = 0x04, HID_1 = 0x1e, HID_0 = 0x27, HID_RETURN = 0x28, HID_ESCAPE = 0x29,
	HID_BACKSPACE = 0x2a, HID_TAB = 0x2b, HID_SPACE = 0x2c,
	HID_RIGHT = 0x4f, HID_LEFT = 0x50, HID_DOWN = 0x51, HID_UP = 0x52,
	HID_LCTRL = 0xe0, HID_LSHIFT = 0xe1,
};

/* US layout: the punctuation's usages, unshifted and shifted */
static const struct {
	char		c, shifted;
	uint8_t		usage;
} PUNCT[] = {
	{ '-', '_', 0x2d }, { '=', '+', 0x2e }, { '[', '{', 0x2f }, { ']', '}', 0x30 },
	{ '\\', '|', 0x31 }, { ';', ':', 0x33 }, { '\'', '"', 0x34 }, { '`', '~', 0x35 },
	{ ',', '<', 0x36 }, { '.', '>', 0x37 }, { '/', '?', 0x38 },
};
static const char DIGITS_SHIFTED[] = "!@#$%^&*()";	/* 1 to 9, then 0 */

static void tap(unsigned int usage, unsigned int modifier = 0)
{
	if (modifier)
		hid_key(modifier, true);
	hid_key(usage, true);
	hid_key(usage, false);
	if (modifier)
		hid_key(modifier, false);
	hid_flush();
}

/* c's usage, and whether it needs Shift; 0 if none */
static unsigned int usage_of(int c, bool *shift)
{
	*shift = false;
	if (c >= 'a' && c <= 'z')
		return HID_A + (c - 'a');
	if (c >= 'A' && c <= 'Z') {
		*shift = true;
		return HID_A + (c - 'A');
	}
	if (c >= '1' && c <= '9')
		return HID_1 + (c - '1');
	if (c == '0')
		return HID_0;
	for (unsigned int i = 0; i < 10; i++)
		if (c == DIGITS_SHIFTED[i]) {
			*shift = true;
			return i < 9 ? HID_1 + i : HID_0;
		}
	for (const auto &p : PUNCT) {
		if (c == p.c)
			return p.usage;
		if (c == p.shifted) {
			*shift = true;
			return p.usage;
		}
	}
	return 0;
}

/* A character typed on the Mac. Arrows come as ESC [ A to D */
void sim_adb_type(int c)
{
	static int esc;

	if (!s_hid)
		return;
	if (esc == 1) {
		esc = c == '[' ? 2 : 0;
		if (!esc)
			tap(HID_ESCAPE);
		return;
	}
	if (esc == 2) {
		esc = 0;
		switch (c) {
		case 'A': tap(HID_UP); break;
		case 'B': tap(HID_DOWN); break;
		case 'C': tap(HID_RIGHT); break;
		case 'D': tap(HID_LEFT); break;
		}
		return;
	}
	switch (c) {
	case 27:	esc = 1; return;
	case '\r':
	case '\n':	tap(HID_RETURN); return;
	case '\t':	tap(HID_TAB); return;
	case ' ':	tap(HID_SPACE); return;
	case 0x7f:
	case 0x08:	tap(HID_BACKSPACE); return;
	}
	bool shift;
	unsigned int usage = usage_of(c, &shift);
	if (usage) {
		tap(usage, shift ? HID_LSHIFT : 0);
		return;
	}
	/* Control and a letter */
	if (c >= 1 && c <= 26)
		tap(HID_A + (c - 1), HID_LCTRL);
}
