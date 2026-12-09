#ifndef __HID2ADB_H
#define __HID2ADB_H

/*
 * TalkBox's HID keyboards and mice (Bluetooth, USB, the simulator's window) as its ADB keyboard
 * and mouse (adb_keyboard.h, adb_mouse.h).
 *
 * The poller takes the HID devices' events from the manager (hid_manager.h). It takes the
 * keys only while the ADB keyboard can take them: while the keyboard's FIFO is full, they wait
 * in their devices' FIFOs, and so do the events behind them. A device whose own FIFO fills up
 * catches up later (hid_device.h).
 *
 * Keyboard page usages become ADB key codes in their handler 3 form, by key position: the Mac
 * does the layout, and the keyboard folds the right-hand modifiers on handler 2. Caps Lock
 * latches, as on Apple's keyboards: a press locks it (an ADB down), the next unlocks it (an ADB
 * up). A usage held on several keyboards is held once, and is let go of with the last of them;
 * so is an ADB code that several usages give. The mice's button 1 is held while any mouse
 * holds it, and their motion adds up.
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_poll.h"

#include "hid_manager.h"
#include "adb_keyboard.h"
#include "adb_mouse.h"

class Hid2Adb : public Tdl::Poller {
public:
	Hid2Adb(Adb::Keyboard *kbd, Adb::Mouse *mouse);

	virtual void	poll() override;

private:
	void		take(const HidEvent *e);
	void		key(unsigned int usage, bool down);
	void		button(unsigned int button, bool down);

	Adb::Keyboard *	m_kbd;
	Adb::Mouse *	m_mouse;

	/* How many keyboards hold each usage, how many usages hold each ADB code, and the Caps
	 * Lock latch
	 */
	uint8_t		m_hid[256];
	uint8_t		m_adb[128];
	bool		m_caps;
	/* How many mice hold button 1 */
	unsigned int	m_buttons;
};

#endif /* __HID2ADB_H */
