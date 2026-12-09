/*
 * A HID keyboard or mouse of any bus (hid_device.h)
 */
#include "hid_device.h"
#include "hid_manager.h"

#ifndef SIM
#include "btstack_hid_parser.h"
#endif

HidDevice::HidDevice(BusType bus)
	: m_stale(0), m_reported(), m_bus(bus), m_state(ROLE_NONE), m_leds_sent(LEDS_UNSENT)
{
	for (std::atomic<uint32_t> &k : m_current_keys)
		k.store(0, std::memory_order_relaxed);
	m_current_buttons.store(0, std::memory_order_relaxed);
}

/* Call item(tag, data, size) for each short item of a report descriptor, tag being the item's
 * prefix without its size bits. Skip the long items.
 */
template <typename F>
static void for_each_item(const uint8_t *desc, uint16_t len, F item)
{
	for (uint16_t i = 0; i < len; ) {
		uint8_t prefix = desc[i];
		uint8_t size = prefix & 3;
		uint32_t data = 0;

		/* Long items: a size byte and a tag byte, then the data */
		if (prefix == 0xfe) {
			if (i + 1 >= len)
				break;
			i += 3 + desc[i + 1];
			continue;
		}

		/* Short items: 0, 1, 2 or 4 bytes of data, little endian */
		if (size == 3)
			size = 4;
		if (i + 1 + size > len)
			break;
		for (uint8_t b = 0; b < size; b++)
			data |= (uint32_t)desc[i + 1 + b] << (8 * b);
		item(prefix & 0xfc, data, size);
		i += 1 + size;
	}
}

/* Look for the Generic Desktop page's application collections: usage 6 is a keyboard, usage 2
 * a mouse
 */
uint8_t HidDevice::parse_descriptors(const uint8_t *desc, uint16_t len)
{
	uint32_t page = 0, usage = 0;
	uint8_t roles = ROLE_NONE;

	for_each_item(desc, len, [&](uint8_t tag, uint32_t data, uint8_t size) {
		switch (tag) {
		case 0x04:	/* Usage Page */
			page = data;
			break;
		case 0x08:	/* Usage; with 4 bytes, the page is in the top half */
			usage = size == 4 ? data & 0xffff : data;
			break;
		case 0xa0:	/* Collection: 1 is an application collection */
			if (data == 0x01 && page == 0x01) {
				if (usage == 0x06)
					roles |= ROLE_KEYBOARD;
				else if (usage == 0x02)
					roles |= ROLE_MOUSE;
			}
			break;
		}
	});
	return roles;
}

/* Return the ID of the first output report on the LED page (0x08), 0 if the descriptor has no
 * report IDs, or -1 if it has no such report
 */
static int led_report_id(const uint8_t *desc, uint16_t len)
{
	uint32_t page = 0, id = 0;
	int found = -1;

	for_each_item(desc, len, [&](uint8_t tag, uint32_t data, uint8_t) {
		switch (tag) {
		case 0x04:	/* Usage Page */
			page = data;
			break;
		case 0x84:	/* Report ID */
			id = data;
			break;
		case 0x90:	/* Output */
			if (found < 0 && page == 0x08)
				found = id;
			break;
		}
	});
	return found;
}

void HidDevice::claim(uint8_t roles)
{
	m_leds_sent = LEDS_UNSENT;
	m_state.store(roles, std::memory_order_release);
}

/* Look for the LED report only when there is something to send. A keyboard without one
 * counts as sent.
 */
void HidDevice::update_leds(const uint8_t *desc, uint16_t desc_len)
{
	uint8_t leds = HidManager::leds();
	int id;

	if (!live() || !(roles() & ROLE_KEYBOARD) || leds == m_leds_sent)
		return;
	id = led_report_id(desc, desc_len);
	if (id < 0 || send_leds(id, leds))
		m_leds_sent = leds;
}

/* Clear the current state before adding to the stale count, and add to the count before
 * setting the dead mark, so that get_next_event() sees all of it once it sees the dead mark
 */
void HidDevice::release()
{
	unsigned int n = __builtin_popcount(m_current_buttons.load(std::memory_order_relaxed));

	for (std::atomic<uint32_t> &k : m_current_keys) {
		n += __builtin_popcount(k.load(std::memory_order_relaxed));
		k.store(0, std::memory_order_relaxed);
	}
	m_current_buttons.store(0, std::memory_order_relaxed);
	std::atomic_thread_fence(std::memory_order_seq_cst);
	if (n)
		m_stale.fetch_add(n, std::memory_order_release);
	m_state.store(m_state.load(std::memory_order_relaxed) | DEAD, std::memory_order_release);
}

/* Return the role an event counts as: keys are ROLE_KEYBOARD, buttons and motion ROLE_MOUSE */
static uint8_t event_role(const HidEvent &e)
{
	return e.kind == HidEvent::KEY ? HidDevice::ROLE_KEYBOARD : HidDevice::ROLE_MOUSE;
}

/* Read the dead mark first. Once it is set, the bus changes nothing more, so an empty FIFO
 * and a stale count of 0 after that mean that all the ups are out, and the device can be
 * freed.
 *
 * Read the stale count before the FIFO. The bus queues nothing while the count isn't 0, so
 * once the FIFO is empty, everything it queued before is out.
 */
bool HidDevice::get_next_event(uint8_t roles, HidEvent *e)
{
	bool dead = state() & DEAD;
	uint32_t stale = m_stale.load(std::memory_order_acquire);
	const HidEvent *head;
	HidEvent next;
	State current;

	while ((head = m_fifo.peek())) {
		if (!(event_role(*head) & roles))
			return false;
		next = *head;
		m_fifo.pop();
		/* Drop a change that already went out from the current state */
		if (next.kind != HidEvent::MOTION && !apply(&m_reported, next))
			continue;
		*e = next;
		return true;
	}

	/* While the device is stale, return the differences between the current state and the
	 * reported state. Leave the count as it is when returning one: the current state can
	 * have a change that the bus hasn't counted yet, and might still queue. Take 1 off the
	 * count when finding none, so it gets to 0 only once everything counted is out.
	 */
	if (stale) {
		load_current(&current);
		if (next_change(m_reported, current, &next)) {
			if (!(event_role(next) & roles))
				return false;
			apply(&m_reported, next);
			*e = next;
			return true;
		}
		m_stale.fetch_sub(1, std::memory_order_relaxed);
		return false;
	}

	if (dead)
		m_state.store(ROLE_NONE, std::memory_order_release);
	return false;
}

/* Only the bus queues, so the room it sees stays */
bool HidDevice::queue_raw_event(const HidEvent &e)
{
	State s;

	if (m_stale.load(std::memory_order_relaxed) || !m_fifo.room())
		return false;
	if (e.kind == HidEvent::MOTION) {
		queue_state(nullptr, nullptr, e.delta.dx, e.delta.dy);
		return true;
	}
	load_current(&s);
	if (apply(&s, e))
		queue_state(s.keys, &s.buttons, 0, 0);
	return true;
}

/* Store the new state, then read the stale count, with a full fence in between. Add the
 * changes that weren't queued to the count after storing the state, so get_next_event()
 * sees them in the state once it sees the count. A change that goes out from the state and
 * is also queued goes out once, as get_next_event() drops the second one.
 */
void HidDevice::queue_state(const uint32_t *keys, const uint32_t *buttons, int16_t dx,
			    int16_t dy)
{
	State was, now;
	HidEvent e;
	unsigned int n;

	load_current(&was);
	now = was;
	if (keys) {
		for (unsigned int w = 0; w < 8; w++) {
			now.keys[w] = keys[w];
			m_current_keys[w].store(keys[w], std::memory_order_relaxed);
		}
	}
	if (buttons) {
		now.buttons = *buttons;
		m_current_buttons.store(*buttons, std::memory_order_relaxed);
	}
	std::atomic_thread_fence(std::memory_order_seq_cst);

	/* Queue nothing while stale. Motion that doesn't fit is lost. */
	if (!m_stale.load(std::memory_order_relaxed)) {
		if (dx || dy)
			m_fifo.try_push(HidEvent::motion(dx, dy));
		while (next_change(was, now, &e) && m_fifo.try_push(e))
			apply(&was, e);
	}

	/* Count the changes left */
	n = __builtin_popcount(was.buttons ^ now.buttons);
	for (unsigned int w = 0; w < 8; w++)
		n += __builtin_popcount(was.keys[w] ^ now.keys[w]);
	if (n)
		m_stale.fetch_add(n, std::memory_order_release);
}

/* The modifiers, usages 0xe0 to 0xe7, are the low byte of the last word of the keys */
#define MOD_WORD	7
#define MOD_BITS	0xffu

/* Find the first change from one state to another, in the order the changes go out: the
 * key ups with the modifiers last, the key downs with the modifiers first, then the button
 * ups and downs. Return false if the states are the same.
 */
bool HidDevice::next_change(const State &from, const State &to, HidEvent *e)
{
	static const struct {
		bool	down;
		bool	mods;
	} passes[] = {
		{ false, false }, { false, true }, { true, true }, { true, false },
	};

	for (const auto &p : passes) {
		for (unsigned int w = 0; w < 8; w++) {
			uint32_t bits = p.down ? to.keys[w] & ~from.keys[w] :
						 from.keys[w] & ~to.keys[w];
			uint32_t mods = w == MOD_WORD ? MOD_BITS : 0;

			bits &= p.mods ? mods : ~mods;
			if (bits) {
				*e = HidEvent::key(w * 32 + __builtin_ctz(bits), p.down);
				return true;
			}
		}
	}

	uint32_t ups = from.buttons & ~to.buttons, downs = to.buttons & ~from.buttons;

	if (ups)
		*e = HidEvent::button(__builtin_ctz(ups) + 1, false);
	else if (downs)
		*e = HidEvent::button(__builtin_ctz(downs) + 1, true);
	return ups || downs;
}

/* Apply a key or button change to a state. Return false if the state has it already, or if
 * the code is out of range.
 */
bool HidDevice::apply(State *s, const HidEvent &e)
{
	uint32_t *word, bit;

	if (e.kind == HidEvent::KEY && e.press.code < 256) {
		word = &s->keys[e.press.code >> 5];
		bit = 1u << (e.press.code & 31);
	} else if (e.kind == HidEvent::BUTTON && e.press.code >= 1 && e.press.code <= 32) {
		word = &s->buttons;
		bit = 1u << (e.press.code - 1);
	} else {
		return false;
	}
	if (!(*word & bit) == !e.press.down)
		return false;
	*word ^= bit;
	return true;
}

void HidDevice::load_current(State *s) const
{
	for (unsigned int w = 0; w < 8; w++)
		s->keys[w] = m_current_keys[w].load(std::memory_order_relaxed);
	s->buttons = m_current_buttons.load(std::memory_order_relaxed);
}

#ifndef SIM

/* HID's usage pages, and the Generic Desktop page's X and Y */
#define HID_PAGE_DESKTOP	0x01
#define HID_PAGE_KEYBOARD	0x07
#define HID_PAGE_BUTTON		0x09
#define HID_USAGE_X		0x30
#define HID_USAGE_Y		0x31
/* Keyboard page: too many keys held (the report's keys aren't real), and
 * the first key
 */
#define HID_KEY_ROLLOVER	0x01
#define HID_KEY_FIRST		0x04
/* A main item's Relative bit */
#define HID_ITEM_RELATIVE	0x04

static int16_t hid_clamp16(int32_t v)
{
	return v < INT16_MIN ? INT16_MIN : v > INT16_MAX ? INT16_MAX : v;
}

void HidDevice::queue_report(const uint8_t *desc, uint16_t desc_len, const uint8_t *report,
			     uint16_t len)
{
	if (!desc || !desc_len || !len)
		return;

	btstack_hid_parser_t p;
	uint32_t keys[8] = { };
	uint32_t buttons = 0;
	bool has_keys = false, has_buttons = false, rollover = false;
	int32_t dx = 0, dy = 0;

	btstack_hid_parser_init(&p, desc, desc_len, HID_REPORT_TYPE_INPUT, report, len);
	while (btstack_hid_parser_has_more(&p)) {
		bool relative = p.descriptor_usage_item.descriptor_item.item_value & HID_ITEM_RELATIVE;
		uint16_t page, usage;
		int32_t value;

		/* Arrays: usage the key, value 1 (usage 0: none); bitmaps
		 * and variables: usage the key, value its state
		 */
		btstack_hid_parser_get_field(&p, &page, &usage, &value);
		switch (page) {
		case HID_PAGE_KEYBOARD:
			has_keys = true;
			if (!value)
				break;
			if (usage == HID_KEY_ROLLOVER)
				rollover = true;
			else if (usage >= HID_KEY_FIRST && usage < 256)
				keys[usage >> 5] |= 1u << (usage & 31);
			break;
		case HID_PAGE_BUTTON:
			has_buttons = true;
			if (value && usage >= 1 && usage <= 32)
				buttons |= 1u << (usage - 1);
			break;
		case HID_PAGE_DESKTOP:
			if (!relative)
				break;
			if (usage == HID_USAGE_X)
				dx += value;
			else if (usage == HID_USAGE_Y)
				dy += value;
			break;
		}
	}

	/* Rollover: what is held is unknown, so the keys stay as they were */
	queue_state(has_keys && !rollover ? keys : nullptr, has_buttons ? &buttons : nullptr,
		    hid_clamp16(dx), hid_clamp16(dy));
}

#else /* SIM */

/* The sim builds without BTstack, and its devices queue raw events only */
void HidDevice::queue_report(const uint8_t *desc, uint16_t desc_len, const uint8_t *report,
			     uint16_t len)
{
}

#endif /* SIM */
