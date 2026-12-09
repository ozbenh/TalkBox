/*
 * An Apple Extended Keyboard (adb_keyboard.h)
 */
#include "adb_keyboard.h"

namespace Adb {

	/* R0's byte for no key, and the up bit of a transition */
	#define NO_KEY		0xff
	#define UP		0x80
	/* The LEDs after a reset: all off */
	#define LEDS_OFF	7

	/* The handler that has codes for the right-hand modifiers */
	#define HANDLER_RIGHT	3
	static const uint8_t HANDLERS[] = { 2, HANDLER_RIGHT, 0 };

	/* The modifiers, Caps Lock with them, which diff mode sends first */
	static const uint8_t MODIFIERS[] = { 0x36, 0x37, 0x38, 0x39, 0x3a, 0x7b, 0x7c, 0x7d };
	#define WALK_LEN	(sizeof(MODIFIERS) + 0x80)

	/* The right-hand modifiers, and the left-hand codes they fold onto on handler 2 */
	static const struct {
		uint8_t		right;
		uint8_t		left;
	} TWINS[] = {
		{ 0x7b, 0x38 },		/* Shift */
		{ 0x7c, 0x3a },		/* Option */
		{ 0x7d, 0x36 },		/* Control */
	};

	/* R2's key bits (bit n: R2's bit n + 6, 0 when down), by key code */
	static const struct {
		uint8_t		code;
		uint8_t		bit;
	} R2_KEYS[] = {
		{ 0x33, 8 },			/* Delete */
		{ 0x39, 7 },			/* Caps Lock */
		{ 0x7f, 6 },			/* Reset (Power) */
		{ 0x36, 5 }, { 0x7d, 5 },	/* Control, left and right */
		{ 0x38, 4 }, { 0x7b, 4 },	/* Shift */
		{ 0x3a, 3 }, { 0x7c, 3 },	/* Option */
		{ 0x37, 2 },			/* Command */
		{ 0x47, 1 },			/* Num Lock (Clear) */
		{ 0x6b, 0 },			/* Scroll Lock (F14) */
	};
	#define R2_KEYS_SHIFT	6
	#define R2_LEDS		7

	static bool is_modifier(unsigned int code)
	{
		for (uint8_t m : MODIFIERS)
			if (m == code)
				return true;
		return false;
	}

	/* The key at place i of diff mode's walk: the modifiers, then the other codes */
	static unsigned int walk(unsigned int i)
	{
		return i < sizeof(MODIFIERS) ? MODIFIERS[i] : i - sizeof(MODIFIERS);
	}

	/* The other key of a twin pair, or -1 */
	static int twin_of(unsigned int code)
	{
		for (const auto &t : TWINS) {
			if (code == t.right)
				return t.left;
			if (code == t.left)
				return t.right;
		}
		return -1;
	}

	/* The code on the wire with the left-hand codes only (handler 2) */
	static unsigned int fold(unsigned int code)
	{
		for (const auto &t : TWINS)
			if (code == t.right)
				return t.left;
		return code;
	}

	Keyboard::Keyboard()
		: Device("keyboard", 2, HANDLERS), m_queue(), m_consumed(), m_diff(false),
		  m_cursor(0), m_leds(LEDS_OFF), m_r2(0)
	{
		update_r2();
	}

	bool Keyboard::key(unsigned int code, bool down)
	{
		TDL_ASSERT(code < 0x80);
		return m_queue.try_push(code | (down ? 0 : UP));
	}

	/* folded() tells whether the handler folds the right-hand modifiers */
	bool Keyboard::folded() const
	{
		return handler() != HANDLER_RIGHT;
	}

	/* next_queued() stages up to two transitions from the FIFO into out, as R0's bytes,
	 * and returns how many. It updates "consumed" for each one it takes, sent or not.
	 */
	unsigned int Keyboard::next_queued(uint8_t *out)
	{
		unsigned int n = 0;
		const uint8_t *t;

		while (n < 2 && (t = m_queue.peek())) {
			uint8_t v = *t;
			unsigned int code = v & ~UP;
			bool dn = !(v & UP);

			/* The Power key goes alone, in both bytes */
			if (code == POWER) {
				if (n)
					break;
				m_queue.pop();
				set_down(code, dn);
				out[0] = out[1] = v;
				return 2;
			}
			m_queue.pop();

			/* On handler 2, a twin down already holds the folded code down */
			int twin = twin_of(code);
			bool hidden = folded() && twin >= 0 && down(twin);
			set_down(code, dn);
			if (!hidden)
				out[n++] = (folded() ? fold(code) : code) | (dn ? 0 : UP);
		}
		return n;
	}

	/* next_diff() stages the next keys down in "consumed", up to two, into out, as R0's
	 * bytes, and returns how many: 0 once the walk is over.
	 */
	unsigned int Keyboard::next_diff(uint8_t *out)
	{
		unsigned int n = 0;

		for (; n < 2 && m_cursor < WALK_LEN; m_cursor++) {
			unsigned int code = walk(m_cursor);

			if (m_cursor >= sizeof(MODIFIERS) && is_modifier(code))
				continue;
			if (!down(code))
				continue;
			/* On handler 2, the left-hand twin sends the folded code */
			int twin = twin_of(code);
			if (folded() && twin >= 0 && fold(code) != code && down(twin))
				continue;
			if (code == POWER) {
				if (n)
					break;
				m_cursor++;
				out[0] = out[1] = code;
				return 2;
			}
			out[n++] = folded() ? fold(code) : code;
		}
		return n;
	}

	/* update_r2() rewrites R2's image, if it changed: the keys down in "consumed", and the
	 * LEDs
	 */
	void Keyboard::update_r2()
	{
		uint16_t r2 = 0xffff & ~R2_LEDS;

		for (const auto &k : R2_KEYS)
			if (down(k.code))
				r2 &= ~(1u << (k.bit + R2_KEYS_SHIFT));
		r2 |= m_leds & R2_LEDS;
		if (r2 == m_r2)
			return;
		m_r2 = r2;

		uint8_t image[2] = { (uint8_t)(r2 >> 8), (uint8_t)r2 };
		set_reg(2, image, sizeof(image));
	}

	void Keyboard::poll()
	{
		uint8_t buf[MAX_LEN];
		unsigned int reg, len;
		DevEvent ev;

		while ((ev = check_event(&reg, buf, &len)) != DevEvent_None) {
			if (ev == DevEvent_Reset) {
				/* The Mac forgot every key: diff mode, from the start */
				m_diff = true;
				m_cursor = 0;
				m_leds = LEDS_OFF;
				update_r2();
			} else if (ev == DevEvent_RegWrite && reg == 2) {
				m_leds = buf[1] & R2_LEDS;
				update_r2();
			}
		}

		if (!r0_free())
			return;

		uint8_t out[2];
		unsigned int n = 0;
		if (m_diff) {
			n = next_diff(out);
			m_diff = n > 0;
		}
		if (!m_diff) {
			n = next_queued(out);
			update_r2();
		}
		if (!n)
			return;
		if (n == 1)
			out[1] = NO_KEY;
		/* If a reset came meanwhile, the next poll takes it */
		post_r0(out, sizeof(out));
	}

};
