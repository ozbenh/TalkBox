/*
 * TalkBox's ADB mouse (src/adb/adb_mouse.cpp) with the engine and a spec Mac: the displacement
 * scaled for each handler and sent 7 bits at a time, the button, the button's changes queued
 * so that a fast double click shows, and a Flush dropping the displacement but sending a held
 * button again.
 */
#include <cstdio>

#include "devices_world.h"

static int delta(uint8_t b)
{
	return b & 0x40 ? (int)(b & 0x7f) - 128 : b & 0x7f;
}

/* The R0s' displacement added up, and clears them */
static void total(World *w, int *x, int *y)
{
	*x = *y = 0;
	for (const Bytes &r : w->reports[3]) {
		CHECK(r.size() == 2);
		*y += delta(r[0]);
		*x += delta(r[1]);
	}
	w->reports[3].clear();
}

static void test_motion()
{
	World w;
	int x, y;

	/* Handler 1: one count for 8 HID counts */
	CHECK(w.mouse.handler() == 1);
	w.mouse.motion(40, 0);
	w.settle();
	CHECK(w.reports[3] == std::vector<Bytes>({ { 0x80, 0x85 } }));
	w.reports[3].clear();

	/* 7 bits at a time, the rest after */
	w.mouse.motion(0, -1000);
	w.settle();
	CHECK(w.reports[3] == std::vector<Bytes>({ { 0xc0, 0x80 }, { 0xc3, 0x80 } }));
	w.reports[3].clear();

	/* Fractions wait */
	w.mouse.motion(3, 0);
	w.settle();
	CHECK(w.reports[3].empty());
	w.mouse.motion(5, 0);
	w.settle();
	CHECK(w.reports[3] == std::vector<Bytes>({ { 0x80, 0x81 } }));
	w.reports[3].clear();

	/* At most 256 counts wait */
	w.mouse.motion(30000, 0);
	w.mouse.motion(30000, 0);
	w.settle();
	total(&w, &x, &y);
	CHECK(x == 255 && y == 0);

	/* Handler 2: one count for 4 */
	CHECK(w.listen(3, 3, { 0x23, 0x02 }) && w.mouse.handler() == 2);
	w.mouse.motion(40, -8);
	w.settle();
	total(&w, &x, &y);
	CHECK(x == 10 && y == -2);
	check_clean(&w);
}

static void test_button()
{
	World w;

	w.mouse.button(1, true);
	w.settle();
	w.mouse.button(2, false);
	w.settle();
	w.mouse.button(1, false);
	w.settle();
	CHECK(w.reports[3] == std::vector<Bytes>({ { 0x00, 0x80 }, { 0x80, 0x80 } }));
	w.reports[3].clear();

	/* A double click between two polls, as a Bluetooth burst brings it: each change in
	 * an R0 of its own, the motion with the first
	 */
	w.mouse.motion(8, 0);
	w.mouse.button(1, true);
	w.mouse.button(1, false);
	w.mouse.button(1, true);
	w.mouse.button(1, false);
	w.settle();
	CHECK(w.reports[3] == std::vector<Bytes>({ { 0x00, 0x81 }, { 0x80, 0x80 },
						   { 0x00, 0x80 }, { 0x80, 0x80 } }));
	w.reports[3].clear();

	/* A Flush: the displacement gone, the held button sent again */
	w.mouse.button(1, true);
	w.settle();
	w.reports[3].clear();
	w.hold = true;
	w.mouse.motion(400, 0);
	CHECK(w.flush(3));
	w.hold = false;
	w.settle();
	CHECK(w.reports[3] == std::vector<Bytes>({ { 0x00, 0x80 } }));
	check_clean(&w);
}

int main()
{
	Tdl::Core::boot();
	test_motion();
	test_button();
	return test_result();
}
