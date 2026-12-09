/*
 * TalkBox's HID keyboards and mice as its ADB keyboard and mouse (hid2adb.h)
 */
#include "hid2adb.h"

/* HID's Caps Lock, and ADB's */
#define HID_CAPS	0x39
#define ADB_CAPS	0x39

#define NONE		0xff

/* ADB key codes (the Apple Extended Keyboard's, handler 3) by usage, from 0x00 to 0x67 */
static const uint8_t KEYS[] = {
	/* 0x00 */ NONE, NONE, NONE, NONE,
	/* 0x04 a-z */ 0x00, 0x0b, 0x08, 0x02, 0x0e, 0x03, 0x05, 0x04, 0x22, 0x26, 0x28, 0x25,
		       0x2e, 0x2d, 0x1f, 0x23, 0x0c, 0x0f, 0x01, 0x11, 0x20, 0x09, 0x0d, 0x07,
		       0x10, 0x06,
	/* 0x1e 1-0 */ 0x12, 0x13, 0x14, 0x15, 0x17, 0x16, 0x1a, 0x1c, 0x19, 0x1d,
	/* 0x28 Return, Escape, Backspace (Delete), Tab, Space, - = [ ] \ */
		       0x24, 0x35, 0x33, 0x30, 0x31, 0x1b, 0x18, 0x21, 0x1e, 0x2a,
	/* 0x32 non-US #, ; ' ` , . / Caps Lock */
		       0x2a, 0x29, 0x27, 0x32, 0x2b, 0x2f, 0x2c, 0x39,
	/* 0x3a F1-F12 */ 0x7a, 0x78, 0x63, 0x76, 0x60, 0x61, 0x62, 0x64, 0x65, 0x6d, 0x67, 0x6f,
	/* 0x46 Print Screen, Scroll Lock, Pause: F13-F15 */ 0x69, 0x6b, 0x71,
	/* 0x49 Insert (Help), Home, Page Up, Delete (forward), End, Page Down */
		       0x72, 0x73, 0x74, 0x75, 0x77, 0x79,
	/* 0x4f Right, Left, Down, Up */ 0x3c, 0x3b, 0x3d, 0x3e,
	/* 0x53 Num Lock (Clear), KP / * - + Enter */ 0x47, 0x4b, 0x43, 0x4e, 0x45, 0x4c,
	/* 0x59 KP 1-9, 0, . */ 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5b, 0x5c, 0x52, 0x41,
	/* 0x64 non-US \ (ISO), Application, Power, KP = */ 0x0a, NONE, 0x7f, 0x51,
};

/* From usage 0xe0: left Control, Shift, Alt (Option), GUI (Command), then the right ones */
static const uint8_t MODS[] = { 0x36, 0x38, 0x3a, 0x37, 0x7d, 0x7b, 0x7c, 0x37 };

/* The ADB code of a keyboard page usage, or -1 for a key ADB doesn't have */
static int hid_to_adb(unsigned int usage)
{
	uint8_t code = NONE;

	if (usage < sizeof(KEYS))
		code = KEYS[usage];
	else if (usage >= 0xe0 && usage <= 0xe7)
		code = MODS[usage - 0xe0];
	return code == NONE ? -1 : code;
}

Hid2Adb::Hid2Adb(Adb::Keyboard *kbd, Adb::Mouse *mouse)
	: m_kbd(kbd), m_mouse(mouse), m_hid(), m_adb(), m_caps(false), m_buttons(0)
{
}

void Hid2Adb::poll()
{
	HidEvent e;

	/* The Mac sets Num Lock and Scroll Lock (Listen R2, 0 is on, in HID's bit order), and
	 * Caps Lock is the latch
	 */
	HidManager::set_leds((~m_kbd->leds() & (HidManager::LED_NUM | HidManager::LED_SCROLL)) |
			     (m_caps ? HidManager::LED_CAPS : 0));

	/* One key at a time: can_take() says whether the keyboard has room for the next */
	while (HidManager::get_next_event(HidDevice::ROLE_MOUSE |
					   (m_kbd->can_take() ? HidDevice::ROLE_KEYBOARD : 0), &e))
		take(&e);
}

void Hid2Adb::take(const HidEvent *e)
{
	switch (e->kind) {
	case HidEvent::KEY:
		key(e->press.code, e->press.down);
		break;
	case HidEvent::BUTTON:
		button(e->press.code, e->press.down);
		break;
	case HidEvent::MOTION:
		m_mouse->motion(e->delta.dx, e->delta.dy);
		break;
	}
}

/* key() makes at most one keyboard transition, which can_take() said it has room for */
void Hid2Adb::key(unsigned int usage, bool down)
{
	if (usage >= sizeof(m_hid))
		return;
	/* Held on another keyboard already, or still held on one */
	if (down) {
		if (m_hid[usage] == 0xff || m_hid[usage]++)
			return;
	} else if (!m_hid[usage] || --m_hid[usage]) {
		return;
	}

	/* Caps Lock latches: a press locks it, the next unlocks it */
	if (usage == HID_CAPS) {
		if (down) {
			m_caps = !m_caps;
			m_kbd->key(ADB_CAPS, m_caps);
		}
		return;
	}

	int code = hid_to_adb(usage);
	if (code < 0)
		return;
	if (down) {
		if (!m_adb[code]++)
			m_kbd->key(code, true);
	} else if (m_adb[code] && !--m_adb[code]) {
		m_kbd->key(code, false);
	}
}

void Hid2Adb::button(unsigned int button, bool down)
{
	if (button != 1)
		return;
	if (down) {
		if (!m_buttons++)
			m_mouse->button(1, true);
	} else if (m_buttons && !--m_buttons) {
		m_mouse->button(1, false);
	}
}
