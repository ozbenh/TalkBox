/*
 * TalkBox's ADB keyboard (src/adb/adb_keyboard.cpp) with the engine and a spec Mac: R0 from its
 * FIFO, the Power key alone, the full FIFO refusing, diff mode after a Flush and a reset, the
 * handler 2 folding and its twin rule, R2's image and the LEDs.
 */
#include <cstdio>

#include "devices_world.h"

/* ADB codes */
#define A		0x00
#define S		0x01
#define DELETE		0x33
#define SHIFT		0x38
#define RSHIFT		0x7b
#define POWER		0x7f

typedef std::vector<Transition> Keys;

/* Transitions two to an R0, in order */
static void test_normal()
{
	World w;

	CHECK(w.kbd.key(A, true) && w.kbd.key(S, true) && w.kbd.key(A, false) &&
	      w.kbd.key(S, false));
	w.settle();
	CHECK(w.reports[2].size() == 2);
	CHECK(w.keys() == Keys({ { A, true }, { S, true }, { A, false }, { S, false } }));
	check_clean(&w);
}

/* The Power key has its R0 to itself, in both bytes */
static void test_power()
{
	World w;

	w.kbd.key(A, true);
	w.kbd.power_key(true);
	w.kbd.key(S, true);
	w.settle();
	CHECK(w.reports[2] == std::vector<Bytes>({ { A, 0xff }, { POWER, POWER }, { S, 0xff } }));
	w.reports[2].clear();
	w.kbd.power_key(false);
	w.kbd.key(A, false);
	w.kbd.key(S, false);
	w.settle();
	CHECK(w.reports[2] == std::vector<Bytes>({ { 0xff, 0xff }, { 0x80 | A, 0x80 | S } }));
	check_clean(&w);
}

/* A full FIFO refuses, and what it holds goes out in order */
static void test_full()
{
	World w;
	Keys want;

	for (unsigned int i = 0; i < Adb::Keyboard::QUEUE; i++) {
		unsigned int code = i % (Adb::Keyboard::QUEUE / 2);
		bool down = i < Adb::Keyboard::QUEUE / 2;
		CHECK(w.kbd.can_take() && w.kbd.key(code, down));
		want.push_back({ code, down });
	}
	CHECK(!w.kbd.can_take() && !w.kbd.key(S, true));
	w.settle();
	CHECK(w.keys() == want);
	CHECK(w.kbd.can_take());
	check_clean(&w);
}

/* After a Flush, then a reset of the bus, the keys held go again as downs, modifiers first,
 * and the FIFO waits in order
 */
static void test_diff()
{
	World w;

	w.kbd.key(A, true);
	w.kbd.key(SHIFT, true);
	w.settle();
	CHECK(w.keys() == Keys({ { A, true }, { SHIFT, true } }));

	/* The poller sees the Flush only after the keys are queued */
	w.hold = true;
	w.kbd.key(S, true);
	w.kbd.key(A, false);
	CHECK(w.flush(2));
	w.hold = false;
	w.settle();
	CHECK(w.reports[2] == std::vector<Bytes>({ { SHIFT, A }, { S, 0x80 | A } }));
	w.reports[2].clear();

	w.hold = true;
	CHECK(w.start_mac());
	w.hold = false;
	w.settle();
	CHECK(w.keys() == Keys({ { SHIFT, true }, { S, true } }));
	check_clean(&w);
}

/* On handler 2 the right Shift is the left one's, and a twin's change isn't sent while the
 * other is down; on handler 3 it has its own code
 */
static void test_handlers()
{
	World w;

	CHECK(w.kbd.handler() == 2);
	w.kbd.key(RSHIFT, true);
	w.kbd.key(SHIFT, true);
	w.kbd.key(RSHIFT, false);
	w.kbd.key(SHIFT, false);
	w.settle();
	CHECK(w.keys() == Keys({ { SHIFT, true }, { SHIFT, false } }));

	/* Both down, then a Flush: one down */
	w.kbd.key(SHIFT, true);
	w.kbd.key(RSHIFT, true);
	w.settle();
	CHECK(w.keys() == Keys({ { SHIFT, true } }));
	CHECK(w.flush(2));
	w.settle();
	CHECK(w.keys() == Keys({ { SHIFT, true } }));
	w.kbd.key(SHIFT, false);
	w.kbd.key(RSHIFT, false);
	w.settle();
	CHECK(w.keys() == Keys({ { SHIFT, false } }));

	CHECK(w.listen(2, 3, { 0x22, 0x03 }) && w.kbd.handler() == 3);
	w.kbd.key(RSHIFT, true);
	w.kbd.key(RSHIFT, false);
	w.settle();
	CHECK(w.keys() == Keys({ { RSHIFT, true }, { RSHIFT, false } }));
	check_clean(&w);
}

/* R2: the keys held, and the LEDs, off again after a Flush */
static void test_r2()
{
	World w;

	CHECK(w.talk(2, 2) == Bytes({ 0xff, 0xff }));
	w.kbd.key(SHIFT, true);
	w.settle();
	CHECK(w.talk(2, 2) == Bytes({ 0xfb, 0xff }));
	w.kbd.key(SHIFT, false);
	w.kbd.key(DELETE, true);
	w.settle();
	CHECK(w.talk(2, 2) == Bytes({ 0xbf, 0xff }));

	/* Caps Lock's LED on */
	CHECK(w.listen(2, 2, { 0xff, 0xfd }) && w.kbd.leds() == 5);
	CHECK(w.talk(2, 2) == Bytes({ 0xbf, 0xfd }));
	CHECK(w.flush(2));
	CHECK(w.kbd.leds() == 7);
	CHECK(w.talk(2, 2) == Bytes({ 0xbf, 0xff }));
	check_clean(&w);
}

int main()
{
	Tdl::Core::boot();
	test_normal();
	test_power();
	test_full();
	test_diff();
	test_handlers();
	test_r2();
	return test_result();
}
