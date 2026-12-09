#ifndef __ADB_POWER_H
#define __ADB_POWER_H

/*
 * ADB's power key and +5 V. This isn't an ADB device, but it reports the power button as
 * the keyboard's Power key. It is a poller, for the main loop.
 *
 * The +5 V tells whether the Mac is on, at ON_MV or more. The object prints a "[pwr]"
 * line when the Mac goes on or off, and every second while the Mac is on with its +5 V
 * under LOW_MV or over HIGH_MV.
 *
 * The power button grounds ADB pin 2 by itself, which is what switches a Mac on. With the
 * Mac on, the object also reports it as the keyboard's Power key (7F 7F down, FF FF up,
 * adb_keyboard.h), as a keyboard does. So a button held while the Mac comes up is reported
 * then, and with the Mac off none is.
 *
 * press() (from 'p' on the console) holds ADB pin 2 low with the Mac off, until the +5 V
 * is there or for PRESS_MAX_US at most. With the Mac on, it types the Power key.
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_poll.h"
#include "tdl_gpio.h"

#include "adb_engine.h"
#include "adb_keyboard.h"

namespace Adb {

	class Power : public Tdl::Poller {
	public:
		static const unsigned int ON_MV = 4000;
		/* The +5 V the console stays quiet about, with the Mac on */
		static const unsigned int LOW_MV = 4500;
		static const unsigned int HIGH_MV = 5500;
		static const uint32_t	SAMPLE_US = 5000;
		static const uint32_t	PRINT_US = 1000000;
		/* A change of the button that lasts this long is one */
		static const uint32_t	DEBOUNCE_US = 20000;
		/* Our own press reads as the button's, so ignore the button for this long
		 * after it
		 */
		static const uint32_t	BLANK_US = 50000;
		static const uint32_t	PRESS_MAX_US = 2000000;
		static const uint32_t	TYPE_US = 100000;

		/* The object types the Power key on kbd, and reads whether the bus is up from
		 * engine for its messages.
		 */
		Power(Keyboard *kbd, const Engine *engine);

		/* Give the power key's pins to the object and set them up. Pass -1 for a pin
		 * the board doesn't have.
		 *
		 * psw_drive_pin drives a transistor that pulls ADB pin 2 (the power switch
		 * line) low while the pin is high, which switches the Mac on. Without it, the
		 * object can't switch the Mac on, and press() only works with the Mac on, as
		 * the Power key.
		 *
		 * psw_read_pin reads ADB pin 2, low while the power button is down, or while
		 * psw_drive_pin pulls it low. The object reports the button as the keyboard's
		 * Power key. Without it, the object ignores the button.
		 *
		 * v5_adc_pin is the ADC pin on a divider from ADB's +5 V, which tells whether
		 * the Mac is on. v5_ratio is the +5 V line's voltage over the pin's. Without
		 * it, the Mac counts as always on.
		 */
		void		configure(int psw_drive_pin, int psw_read_pin,
					  int v5_adc_pin = -1, float v5_ratio = 1.0f);

		/* Switch the Mac on if it is off, or type the Power key if it is on */
		void		press();

		/* Let go of ADB pin 2 at once, if press() holds it. The bomb calls it, as the
		 * poller then never runs again.
		 */
		void		release();

		/* Tell whether the Mac is on, as the +5 V last read says */
		inline bool	mac_on() const			{ return m_on; }

		/* Return the +5 V last read, in mV (0 without a pin to read it) */
		inline unsigned int mv() const			{ return m_mv; }

		virtual void	poll();

	private:
		void		sample(uint64_t now);
		void		read_button(uint64_t now);
		void		report(bool down);

		Keyboard *	m_kbd;
		const Engine *	m_engine;

		Tdl::GPIOPin	m_drive;
		Tdl::GPIOPin	m_read;
		int		m_adc_pin;
		float		m_ratio;

		/* The +5 V as last read. The Mac counts as on where it can't be read. */
		bool		m_sense;
		bool		m_on;
		unsigned int	m_mv, m_pin_mv;
		uint64_t	m_next_sample;
		uint64_t	m_next_print;
		bool		m_printed_on;	/* the Mac's state the console last showed */

		/* The button: as read, since when, debounced, as reported */
		bool		m_raw;
		uint64_t	m_raw_since;
		bool		m_button;
		bool		m_reported;
		uint64_t	m_blank_until;

		/* press(): ADB pin 2 held low, or the key typed */
		bool		m_pressing;
		bool		m_typing;
		uint64_t	m_started;
	};

};

#endif /* __ADB_POWER_H */
