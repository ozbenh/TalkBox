#ifndef __ADB_MOUSE_H
#define __ADB_MOUSE_H

/*
 * A classic Apple mouse (address 3, handler 1, or 2 if the Mac asks), as a device of the
 * engine (adb_device.h).
 *
 * motion() adds the displacement up, scaled: one ADB count for MOUSE_DIVISOR HID counts on
 * handler 2, and for twice that on handler 1, whose counts are twice as coarse. The poller
 * sends up to R0's 7 bits a time, and the rest after.
 *
 * button() queues each change of the button in a FIFO, and the poller sends each change in an
 * R0 of its own, with the displacement waiting. So a click between two of the Mac's polls still
 * reaches it, as do both clicks of a double click when a Bluetooth mouse sends its reports in
 * one burst.
 *
 * A reset zeroes the displacement and forgets the button sent, so a held button goes out again.
 * The FIFO waits meanwhile, and the poller skips the changes that the Mac already has.
 *
 * motion() may run in any context, on any processor. button() runs in one context, the FIFO's
 * producer, which may be another processor than the poller's.
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_shared_fifo.h"
#include "tdl_shared_word.h"

#include "adb_device.h"

namespace Adb {

	class Mouse : public Device {
	public:
		/* HID counts per ADB count, on handler 2 */
		static const int MOUSE_DIVISOR = 4;
		/* The changes of the button that the FIFO holds */
		static const unsigned int QUEUE = 8;

		Mouse();

		/* motion() adds dx, dy, in HID counts */
		void		motion(int dx, int dy);
		/* button() queues a change of button 1, the mouse's only one. It drops the
		 * change if the FIFO is full.
		 */
		void		button(unsigned int button, bool down);

		virtual void	poll() override;

	private:
		/* The displacement waiting, in 1/FRAC ADB counts */
		struct Motion {
			int16_t		x;
			int16_t		y;
		};

		Tdl::SharedWord<Motion>	m_motion;
		/* Changes of the button waiting: 1 down, 0 up */
		Tdl::SharedFifo<uint8_t, QUEUE> m_buttons;

		/* The poller's: the button as of the changes taken from the FIFO, and as
		 * last staged
		 */
		bool		m_held;
		bool		m_sent_button;
	};

};

#endif /* __ADB_MOUSE_H */
