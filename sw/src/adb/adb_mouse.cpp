/*
 * A classic Apple mouse (adb_mouse.h)
 */
#include "adb_mouse.h"

namespace Adb {

	/* The handler with the finer counts */
	#define HANDLER_FINE	2
	static const uint8_t HANDLERS[] = { 1, HANDLER_FINE, 0 };

	/* The displacement is kept in 1/FRAC ADB counts, at most BOUND counts either way */
	#define FRAC		64
	#define BOUND		256
	static_assert(FRAC * BOUND <= INT16_MAX + 1, "the displacement must fit in 16 bits");
	static_assert(FRAC % (2 * Mouse::MOUSE_DIVISOR) == 0, "FRAC must divide by the scale");

	/* R0's 7-bit displacements */
	#define R0_MIN		-64
	#define R0_MAX		63

	static int clamp(int v, int lo, int hi)
	{
		return v < lo ? lo : v > hi ? hi : v;
	}

	Mouse::Mouse()
		: Device("mouse", 3, HANDLERS), m_motion(), m_buttons(), m_held(false),
		  m_sent_button(false)
	{
	}

	void Mouse::motion(int dx, int dy)
	{
		int k = handler() == HANDLER_FINE ? FRAC / MOUSE_DIVISOR : FRAC / (2 * MOUSE_DIVISOR);
		int lim = FRAC * BOUND - 1;

		m_motion.update([dx, dy, k, lim](Motion &m) {
			m.x = clamp(m.x + dx * k, -lim, lim);
			m.y = clamp(m.y + dy * k, -lim, lim);
		});
	}

	void Mouse::button(unsigned int button, bool down)
	{
		if (button == 1)
			m_buttons.try_push(down ? 1 : 0);
	}

	/* R0: byte 0 the button (0 = down) and Y, byte 1 a 1 (no second button) and X */
	void Mouse::poll()
	{
		uint8_t buf[MAX_LEN];
		unsigned int reg, len;
		DevEvent ev;

		while ((ev = check_event(&reg, buf, &len)) != DevEvent_None) {
			if (ev == DevEvent_Reset) {
				m_motion.exchange(Motion());
				m_sent_button = false;
			}
		}
		if (!r0_free())
			return;

		/* Skip the changes that the Mac already has, after a reset */
		const uint8_t *t;

		while ((t = m_buttons.peek()) && (*t != 0) == m_sent_button) {
			m_held = *t != 0;
			m_buttons.pop();
		}

		Motion m = m_motion.load();
		bool b = t ? *t != 0 : m_held;
		int x = clamp(m.x / FRAC, R0_MIN, R0_MAX);
		int y = clamp(m.y / FRAC, R0_MIN, R0_MAX);
		if (!x && !y && b == m_sent_button)
			return;

		uint8_t r0[2] = { (uint8_t)((b ? 0 : 0x80) | (y & 0x7f)), (uint8_t)(0x80 | (x & 0x7f)) };
		if (!post_r0(r0, sizeof(r0)))
			return;
		/* What came meanwhile stays */
		m_motion.update([x, y](Motion &v) {
			v.x -= x * FRAC;
			v.y -= y * FRAC;
		});
		if (t) {
			m_held = b;
			m_buttons.pop();
		}
		m_sent_button = b;
	}

};
