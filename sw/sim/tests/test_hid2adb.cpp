/*
 * TalkBox's HID to ADB (src/hid2adb.cpp) with the keyboard, the mouse, the engine and a spec
 * Mac: usages as ADB codes, Caps Lock latching, a usage held on two keyboards, two usages of
 * one code, the mice's button, events waiting in their FIFO while the keyboard's is full, and
 * the HID manager (src/hid_manager.cpp): the events by role, claims and the counts,
 * HID_EV_DEVICES, what a device's claim() and release() see, what a device lets go of when it
 * is released, how a device whose FIFO was full catches up, and which keyboards get the LEDs
 * (src/hid_device.cpp).
 */
#include <cstdio>

#include "devices_world.h"
#include "hid2adb.h"
#include "hid_manager.h"
#include "events.h"

/* HID usages */
#define HID_A		0x04
#define HID_S		0x16
#define HID_CAPS	0x39
#define HID_BACKSLASH	0x31
#define HID_NONUS_HASH	0x32
#define HID_B		0x05
#define HID_LSHIFT	0xe1
#define HID_RSHIFT	0xe5

/* ADB codes */
#define A		0x00
#define S		0x01
#define CAPS		0x39
#define BACKSLASH	0x2a
#define RSHIFT		0x7b
#define SHIFT		0x38

typedef std::vector<Transition> Keys;

#define KBD		HidDevice::ROLE_KEYBOARD
#define MOUSE		HidDevice::ROLE_MOUSE

/* A device in the manager while it lives: free, and gone from the list when destroyed. Its
 * claim() and release() note what its bus set up.
 */
struct TestDevice : public HidDevice {
	TestDevice(BusType bus) : HidDevice(bus), setup(0), seen_claim(0), seen_release(0),
		led_sends(0), led_id(0), leds(0), led_busy(false)
		{ HidManager::add_free(this); }
	~TestDevice() { HidManager::release(this); }

	void key(unsigned int usage, bool down)
		{ CHECK(queue_raw_event(HidEvent::key(usage, down))); }
	void button(unsigned int b, bool down)
		{ CHECK(queue_raw_event(HidEvent::button(b, down))); }

	/* Report these keys held, and motion, as a bus does with a report */
	void report(std::initializer_list<unsigned int> usages, int16_t dx = 0, int16_t dy = 0)
	{
		uint32_t keys[8] = { };

		for (unsigned int u : usages)
			keys[u >> 5] |= 1u << (u & 31);
		queue_state(keys, nullptr, dx, dy);
	}

	virtual void claim(uint8_t roles) override
		{ HidDevice::claim(roles); seen_claim = setup; }
	virtual void release() override
		{ seen_release = setup; HidDevice::release(); }

	/* Note each send, and whether it could start */
	virtual bool send_leds(uint8_t report_id, uint8_t l) override
		{ led_sends++; led_id = report_id; leds = l; return !led_busy; }

	unsigned int	setup, seen_claim, seen_release;
	unsigned int	led_sends;
	uint8_t		led_id, leds;
	bool		led_busy;
};

/* Find a free device of bus and claim it, as a bus does; nullptr if there is none */
static HidDevice *claim(HidDevice::BusType bus, uint8_t roles)
{
	HidDevice *d = HidManager::find_free(bus);

	if (d)
		HidManager::claim(d, roles);
	return d;
}

/* Read all the events there are, and return them. Poll as the main loop does, many times:
 * a stale device returns nothing on some polls while it catches up.
 */
static std::vector<HidEvent> drain(uint8_t roles = KBD | MOUSE)
{
	std::vector<HidEvent> got;
	HidEvent e;

	for (unsigned int i = 0; i < 4 * HID_FIFO_LEN; i++) {
		if (HidManager::get_next_event(roles, &e))
			got.push_back(e);
	}
	return got;
}

/* The manager's loop, and the HID_EV_DEVICES it sends */
static Tdl::PollLoop s_loop;
static struct DeviceEvents : public Tdl::EventReceiver {
	virtual bool event(const Tdl::event_t &ev) override
		{ count += ev.type == HID_EV_DEVICES; return true; }

	unsigned int	count = 0;
} s_device_events;

/* Poll the manager's loop, and return how many HID_EV_DEVICES it sent */
static unsigned int device_events()
{
	s_device_events.count = 0;
	s_loop.poll();
	return s_device_events.count;
}

static bool is_key(const HidEvent &e, unsigned int usage, bool down)
{
	return e.kind == HidEvent::KEY && e.press.code == usage && e.press.down == down;
}

/* Two combo devices, one on USB and one on Bluetooth */
struct HidWorld : public World {
	HidWorld() : hid(&kbd, &mouse), usb(HidDevice::BUS_USB), bt(HidDevice::BUS_BT),
		     dev{ &usb, &bt }
	{
		CHECK(claim(HidDevice::BUS_USB, KBD | MOUSE) == &usb);
		CHECK(claim(HidDevice::BUS_BT, KBD | MOUSE) == &bt);
		hid.attach(&loop);
	}

	void key(unsigned int src, unsigned int usage, bool down) { dev[src]->key(usage, down); }
	void button(unsigned int src, unsigned int b, bool down) { dev[src]->button(b, down); }

	Hid2Adb		hid;
	TestDevice	usb, bt;
	TestDevice *	dev[2];
};

static void test_keys()
{
	HidWorld w;

	/* By position, the right Shift with its own code (the keyboard folds it) */
	w.key(0, HID_A, true);
	w.key(0, HID_RSHIFT, true);
	w.key(0, HID_RSHIFT, false);
	w.key(0, HID_A, false);
	w.settle();
	CHECK(w.keys() == Keys({ { A, true }, { SHIFT, true }, { SHIFT, false }, { A, false } }));

	/* Caps Lock latches */
	w.key(0, HID_CAPS, true);
	w.key(0, HID_CAPS, false);
	w.settle();
	CHECK(w.keys() == Keys({ { CAPS, true } }));
	w.key(0, HID_CAPS, true);
	w.key(0, HID_CAPS, false);
	w.settle();
	CHECK(w.keys() == Keys({ { CAPS, false } }));

	/* A usage held on two keyboards is held once. The sources' FIFOs are taken one after
	 * the other, so each step settles first.
	 */
	w.key(0, HID_S, true);
	w.key(1, HID_S, true);
	w.settle();
	CHECK(w.keys() == Keys({ { S, true } }));
	w.key(0, HID_S, false);
	w.settle();
	CHECK(w.keys().empty());
	w.key(1, HID_S, false);
	w.settle();
	CHECK(w.keys() == Keys({ { S, false } }));

	/* Two usages of one code */
	w.key(0, HID_BACKSLASH, true);
	w.key(0, HID_NONUS_HASH, true);
	w.key(0, HID_BACKSLASH, false);
	w.settle();
	CHECK(w.keys() == Keys({ { BACKSLASH, true } }));
	w.key(0, HID_NONUS_HASH, false);
	w.settle();
	CHECK(w.keys() == Keys({ { BACKSLASH, false } }));
	check_clean(&w);
}

/* While the keyboard's FIFO is full, the events wait in theirs, in order */
static void test_full()
{
	HidWorld w;
	Keys want;

	w.hold = true;
	for (unsigned int i = 0; i < 20; i++) {
		w.key(0, HID_A + i, true);
		w.key(0, HID_A + i, false);
	}
	w.run_for(Sim::ms(5));
	CHECK(!w.kbd.can_take());
	w.hold = false;
	w.settle();
	std::vector<Transition> got = w.keys();
	CHECK(got.size() == 40);
	for (unsigned int i = 0; i < got.size() && i < 40; i++)
		CHECK(got[i].down == !(i & 1));
	check_clean(&w);
}

/* Button 1 is held while any mouse holds it */
static void test_button()
{
	HidWorld w;

	w.button(0, 1, true);
	w.button(1, 1, true);
	w.settle();
	w.button(0, 1, false);
	w.settle();
	CHECK(w.reports[3] == std::vector<Bytes>({ { 0x00, 0x80 } }));
	w.reports[3].clear();
	w.button(1, 1, false);
	w.settle();
	CHECK(w.reports[3] == std::vector<Bytes>({ { 0x80, 0x80 } }));
	check_clean(&w);
}

/* An event waits while its role isn't taken, and so do those behind it on its device; the
 * other devices' go on
 */
static void test_roles()
{
	TestDevice a(HidDevice::BUS_USB), b(HidDevice::BUS_BT);
	HidEvent e;

	claim(HidDevice::BUS_USB, KBD | MOUSE);
	claim(HidDevice::BUS_BT, MOUSE);
	a.key(HID_A, true);
	a.button(1, true);
	b.button(1, true);
	CHECK(HidManager::get_next_event(MOUSE, &e) && e.kind == HidEvent::BUTTON &&
	      e.press.down);
	CHECK(!HidManager::get_next_event(MOUSE, &e));
	CHECK(HidManager::get_next_event(KBD | MOUSE, &e) && e.kind == HidEvent::KEY &&
	      e.press.code == HID_A);
	CHECK(HidManager::get_next_event(MOUSE, &e) && e.kind == HidEvent::BUTTON);
	CHECK(!HidManager::get_next_event(KBD | MOUSE, &e));
	CHECK(device_events() == 1 && device_events() == 0);
}

/* The live devices by bus and role: a combo counts as both. Claims take the free devices of
 * their bus only.
 */
static void test_counts()
{
	TestDevice usb0(HidDevice::BUS_USB), usb1(HidDevice::BUS_USB), bt(HidDevice::BUS_BT);

	CHECK(HidManager::count(HidDevice::BUS_USB, HidDevice::ROLE_KEYBOARD) == 0);
	CHECK(claim(HidDevice::BUS_USB, KBD) == &usb0);
	CHECK(claim(HidDevice::BUS_USB, KBD | MOUSE) == &usb1);
	CHECK(!claim(HidDevice::BUS_USB, KBD));
	CHECK(claim(HidDevice::BUS_BT, MOUSE) == &bt);
	CHECK(!claim(HidDevice::BUS_SIM, KBD));
	CHECK(HidManager::count(HidDevice::BUS_USB, HidDevice::ROLE_KEYBOARD) == 2);
	CHECK(HidManager::count(HidDevice::BUS_USB, HidDevice::ROLE_MOUSE) == 1);
	CHECK(HidManager::count(HidDevice::BUS_BT, HidDevice::ROLE_KEYBOARD) == 0);
	CHECK(HidManager::count(HidDevice::BUS_BT, HidDevice::ROLE_MOUSE) == 1);

	/* Released, a device counts no more, and is free for the next claim once its events
	 * are read
	 */
	HidManager::release(&usb0);
	CHECK(HidManager::count(HidDevice::BUS_USB, HidDevice::ROLE_KEYBOARD) == 1);
	CHECK(!claim(HidDevice::BUS_USB, MOUSE));
	drain();
	CHECK(claim(HidDevice::BUS_USB, MOUSE) == &usb0);
	CHECK(HidManager::count(HidDevice::BUS_USB, HidDevice::ROLE_MOUSE) == 2);

	HidManager::release(&usb0);
	HidManager::release(&usb1);
	HidManager::release(&bt);
	for (unsigned int b = 0; b < HidDevice::BUS_COUNT; b++) {
		CHECK(HidManager::count((HidDevice::BusType)b, HidDevice::ROLE_KEYBOARD) == 0);
		CHECK(HidManager::count((HidDevice::BusType)b, HidDevice::ROLE_MOUSE) == 0);
	}
	device_events();
}

/* The bus sets a device up before it claims it, and forgets it after it releases it: the
 * device's claim() and release() see what it set up
 */
static void test_claim()
{
	TestDevice d(HidDevice::BUS_USB);

	CHECK(HidManager::find_free(HidDevice::BUS_USB) == &d && !d.live());
	d.setup = 7;
	HidManager::claim(&d, KBD);
	CHECK(d.live() && d.seen_claim == 7 && !HidManager::find_free(HidDevice::BUS_USB));
	HidManager::release(&d);
	d.setup = 0;
	CHECK(!d.live() && d.dead() && d.seen_release == 7);

	/* Released twice: the second does nothing */
	HidManager::release(&d);
	CHECK(d.seen_release == 7);
	CHECK(HidManager::count(HidDevice::BUS_USB, HidDevice::ROLE_KEYBOARD) == 0);
	drain();
	CHECK(d.is_free());
	device_events();
}

/* A device released lets go of what it held, and its FIFO is still emptied */
static void test_release()
{
	HidWorld w;

	w.key(0, HID_A, true);
	w.key(0, HID_RSHIFT, true);
	w.button(0, 1, true);
	w.settle();
	CHECK(w.keys() == Keys({ { A, true }, { SHIFT, true } }));
	w.reports[3].clear();

	HidManager::release(&w.usb);
	CHECK(!w.usb.live() && !HidManager::find_free(HidDevice::BUS_USB));
	w.settle();
	CHECK(w.usb.is_free());
	std::vector<Transition> got = w.keys();
	CHECK(got.size() == 2 && !got[0].down && !got[1].down);
	CHECK(w.reports[3] == std::vector<Bytes>({ { 0x80, 0x80 } }));

	/* Claimed again, it holds nothing */
	CHECK(claim(HidDevice::BUS_USB, KBD) == &w.usb);
	HidManager::release(&w.usb);
	w.settle();
	CHECK(w.keys().empty());
	check_clean(&w);
}

/* A device whose FIFO is full goes stale: what changes then waits in its current state, even
 * once the FIFO has room, and goes out after the FIFO, modifiers pressed first and released
 * last. Motion while stale is lost.
 */
static void test_stale()
{
	TestDevice d(HidDevice::BUS_USB);
	std::vector<HidEvent> got;

	claim(HidDevice::BUS_USB, KBD | MOUSE);
	for (unsigned int i = 0; i < HID_FIFO_LEN / 2; i++) {
		d.report({ HID_A });
		d.report({ });
	}
	d.report({ HID_LSHIFT });
	got = drain(MOUSE);
	CHECK(got.empty());

	/* Room again, but B waits behind the Shift that didn't fit, and the motion is lost */
	HidEvent e;
	for (unsigned int i = 0; i < 10; i++)
		CHECK(HidManager::get_next_event(KBD, &e) && is_key(e, HID_A, !(i & 1)));
	d.report({ HID_B, HID_LSHIFT }, 5, 5);

	got = drain();
	CHECK(got.size() == HID_FIFO_LEN - 10 + 2);
	for (unsigned int i = 0; i + 2 < got.size(); i++)
		CHECK(is_key(got[i], HID_A, !(i & 1)));
	if (got.size() >= 2) {
		CHECK(is_key(got[got.size() - 2], HID_LSHIFT, true));
		CHECK(is_key(got[got.size() - 1], HID_B, true));
	}

	/* Caught up: changes are queued again */
	d.report({ });
	got = drain();
	CHECK(got.size() == 2 && is_key(got[0], HID_B, false) && is_key(got[1], HID_LSHIFT, false));
	d.report({ }, 1, 2);
	got = drain();
	CHECK(got.size() == 1 && got[0].kind == HidEvent::MOTION && got[0].delta.dx == 1 &&
	      got[0].delta.dy == 2);
	HidManager::release(&d);
	drain();
	device_events();
}

/* A device released with a full FIFO still lets go of everything, after its FIFO, and stays
 * dead until then
 */
static void test_dead()
{
	TestDevice d(HidDevice::BUS_USB);
	std::vector<HidEvent> got;

	claim(HidDevice::BUS_USB, KBD);
	for (unsigned int i = 0; i < HID_FIFO_LEN / 2; i++) {
		d.report({ HID_A });
		d.report({ });
	}
	d.report({ HID_A, HID_LSHIFT });
	HidManager::release(&d);
	CHECK(d.dead() && !HidManager::find_free(HidDevice::BUS_USB));
	CHECK(HidManager::count(HidDevice::BUS_USB, HidDevice::ROLE_KEYBOARD) == 0);

	/* Nothing went down from the last report, so nothing goes up */
	got = drain();
	CHECK(got.size() == HID_FIFO_LEN);
	CHECK(d.is_free() && HidManager::find_free(HidDevice::BUS_USB) == &d);

	/* Released with keys down, it sends their ups */
	claim(HidDevice::BUS_USB, KBD);
	d.report({ HID_A, HID_LSHIFT });
	HidManager::release(&d);
	got = drain();
	CHECK(got.size() == 4 && is_key(got[0], HID_LSHIFT, true) && is_key(got[1], HID_A, true) &&
	      is_key(got[2], HID_A, false) && is_key(got[3], HID_LSHIFT, false));
	CHECK(d.is_free());
	device_events();
}

/* A keyboard's descriptor: report 1 has the LEDs. Another one without them. */
static const uint8_t led_desc[] = {
	0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x03,
	0x75, 0x01, 0x95, 0x03, 0x91, 0x02, 0xc0,
};
static const uint8_t no_led_desc[] = { 0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0xc0 };

/* A keyboard gets the LEDs once, again when they change or when it is claimed again, and
 * until a send could start. A mouse, or a keyboard without an LED report, gets nothing.
 */
static void test_leds()
{
	TestDevice kbd(HidDevice::BUS_USB), mouse(HidDevice::BUS_USB), plain(HidDevice::BUS_USB);

	HidManager::claim(&kbd, KBD);
	HidManager::claim(&mouse, MOUSE);
	HidManager::claim(&plain, KBD);
	HidManager::set_leds(HidManager::LED_CAPS);
	kbd.update_leds(led_desc, sizeof(led_desc));
	kbd.update_leds(led_desc, sizeof(led_desc));
	CHECK(kbd.led_sends == 1 && kbd.led_id == 1 && kbd.leds == HidManager::LED_CAPS);
	mouse.update_leds(led_desc, sizeof(led_desc));
	plain.update_leds(no_led_desc, sizeof(no_led_desc));
	CHECK(mouse.led_sends == 0 && plain.led_sends == 0);

	kbd.led_busy = true;
	HidManager::set_leds(HidManager::LED_NUM);
	kbd.update_leds(led_desc, sizeof(led_desc));
	kbd.update_leds(led_desc, sizeof(led_desc));
	CHECK(kbd.led_sends == 3);
	kbd.led_busy = false;
	kbd.update_leds(led_desc, sizeof(led_desc));
	kbd.update_leds(led_desc, sizeof(led_desc));
	CHECK(kbd.led_sends == 4 && kbd.leds == HidManager::LED_NUM);

	HidManager::release(&kbd);
	drain();
	HidManager::claim(&kbd, KBD);
	kbd.update_leds(led_desc, sizeof(led_desc));
	CHECK(kbd.led_sends == 5 && kbd.leds == HidManager::LED_NUM);

	HidManager::release(&kbd);
	HidManager::release(&mouse);
	HidManager::release(&plain);
	drain();
	HidManager::set_leds(0);
	device_events();
}

int main()
{
	Tdl::Core::boot();
	HidManager::init(&s_loop);
	HidManager::set_event_target(&s_device_events);
	test_keys();
	test_full();
	test_button();
	test_roles();
	test_counts();
	test_claim();
	test_release();
	test_stale();
	test_dead();
	test_leds();
	return test_result();
}
