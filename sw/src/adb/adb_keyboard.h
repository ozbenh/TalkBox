#ifndef __ADB_KEYBOARD_H
#define __ADB_KEYBOARD_H

/*
 * An Apple Extended Keyboard (address 2, handler 2, or 3 if the Mac asks), as a device of the
 * engine (adb_device.h).
 *
 * The keyboard takes ADB key codes in their handler 3 form, where the right-hand modifiers have
 * codes of their own (7B Shift, 7C Option, 7D Control), and the Power key (7F). key() queues
 * each transition in a FIFO, which its poller empties into R0, two transitions to an R0. The
 * Power key has its R0 to itself, in both bytes, as Apple's keyboards send it: 7F 7F down,
 * FF FF up.
 *
 * The poller keeps "consumed", the keys down as of the transitions it has staged. A transition
 * changes it when it is staged, so the poller never needs to know whether the R0 went out:
 * - A reset or a Flush makes the Mac forget every key. The poller then sends the keys that
 *   "consumed" holds as downs, modifiers first (diff mode), while the FIFO waits in order, then
 *   goes back to the FIFO. A down that the reset dropped is still in "consumed", so it goes
 *   again; a dropped up leaves the key up, as the Mac has it after the reset.
 * - A collision keeps the R0 staged, and the engine sends it at the next Talk R0.
 *
 * Each transition is encoded with the handler current when it is staged, as Apple's firmware
 * does. On handler 2 the right-hand modifiers fold onto the left-hand codes (38, 3A, 36), and a
 * folded transition isn't sent while its twin is down in "consumed".
 *
 * A handler change does nothing else, as on Apple's keyboards: the A9M3501's Listen R3 only
 * stores the handler ($569), and each press or release picks its code from the handler then
 * ($134, $200; right Option $086, $09C). So a right-hand modifier held across a change stays
 * down on the Mac (Shift held at startup, when the Mac switches to handler 3). The fix, if it
 * matters: a "sent" bitmap in wire codes, and diff mode on a handler change, sending what
 * "consumed" maps to under the new handler against what was sent.
 *
 * Talk R2 answers the keys read live (from "consumed"), with the LEDs the Mac last set with
 * Listen R2.
 *
 * key() and can_take() run in one context, the FIFO's producer, which may be another processor
 * than the poller's. leds() may run anywhere.
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_shared_fifo.h"

#include "adb_device.h"

namespace Adb {

	class Keyboard : public Device {
	public:
		/* The transitions the FIFO holds */
		static const unsigned int QUEUE = 32;
		/* The Power key's code */
		static const unsigned int POWER = 0x7f;

		Keyboard();

		/* key() queues a transition of code (below 80, in its handler 3 form). It
		 * returns false, and drops it, if the FIFO is full.
		 */
		bool		key(unsigned int code, bool down);
		inline bool	power_key(bool down)		{ return key(POWER, down); }

		/* can_take() tells whether key() would take a transition now */
		inline bool	can_take() const		{ return m_queue.room() > 0; }

		/* The LEDs as the Mac set them, Listen R2's 3 low bits (0 = on: bit 0 Num
		 * Lock, 1 Caps Lock, 2 Scroll Lock)
		 */
		inline unsigned int leds() const		{ return m_leds; }

		virtual void	poll() override;

	private:
		bool		folded() const;
		unsigned int	next_queued(uint8_t *out);
		unsigned int	next_diff(uint8_t *out);
		void		update_r2();

		inline bool	down(unsigned int code) const
			{ return m_consumed[code >> 5] & 1u << (code & 31); }
		inline void	set_down(unsigned int code, bool is_down)
		{
			if (is_down)
				m_consumed[code >> 5] |= 1u << (code & 31);
			else
				m_consumed[code >> 5] &= ~(1u << (code & 31));
		}

		/* Transitions waiting: the code, bit 7 for an up */
		Tdl::SharedFifo<uint8_t, QUEUE> m_queue;

		/* The poller's: the keys down as of the transitions staged; diff mode and its
		 * place in the walk over the keys
		 */
		uint32_t	m_consumed[4];
		bool		m_diff;
		unsigned int	m_cursor;

		volatile uint8_t m_leds;
		/* R2's image as last set */
		uint16_t	m_r2;
	};

};

#endif /* __ADB_KEYBOARD_H */
