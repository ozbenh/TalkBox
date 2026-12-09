/*
 * ADB's power key and +5 V (adb_power.h)
 */
#include <cstdio>

#include "tdl_common.h"
#include "tdl_timer.h"

#ifndef SIM
#include <hardware/adc.h>
#include <hardware/gpio.h>
#endif

#include "adb_power.h"
#include "log_subsystems.h"

/* The ADC's readings averaged for one sample, and its reference */
#define ADC_READINGS		8
#define ADC_REF_MV		3300

namespace Adb {

	Power::Power(Keyboard *kbd, const Engine *engine)
		: m_kbd(kbd), m_engine(engine), m_drive(Tdl::GPIOPin::INVALID()),
		  m_read(Tdl::GPIOPin::INVALID()), m_adc_pin(-1), m_ratio(1.0f), m_sense(false),
		  m_on(true), m_mv(0), m_pin_mv(0), m_next_sample(0), m_next_print(0),
		  m_printed_on(false),
		  m_raw(false), m_raw_since(0), m_button(false), m_reported(false),
		  m_blank_until(0), m_pressing(false), m_typing(false), m_started(0)
	{
	}

	void Power::configure(int psw_drive_pin, int psw_read_pin, int v5_adc_pin, float v5_ratio)
	{
		if (psw_drive_pin >= 0) {
			/* Drive it low as an output before connecting it to the pad */
			m_drive = Tdl::GPIOPin(psw_drive_pin, Tdl::gpio_output, false);
#ifndef SIM
			gpio_set_function(psw_drive_pin, GPIO_FUNC_SIO);
			/* No input buffer on it (erratum E9) */
			gpio_set_input_enabled(psw_drive_pin, false);
#endif
		}

		if (psw_read_pin >= 0) {
#ifndef SIM
			gpio_init(psw_read_pin);
#endif
			m_read = Tdl::GPIOPin(psw_read_pin);
			/* The board pulls it up too, but the pad's pull-up keeps it from floating
			 * into presses without that stage
			 */
			m_read.set_pull(Tdl::gpio_pull_up);
		}

		if (v5_adc_pin >= 0) {
#ifdef SIM
			TDL_ASSERT(!"no ADC in the simulator");
#else
			adc_init();
			adc_gpio_init(v5_adc_pin);
#endif
			m_adc_pin = v5_adc_pin;
			m_ratio = v5_ratio;
		}
	}

	void Power::sample(uint64_t now)
	{
		if (m_adc_pin < 0 || now < m_next_sample)
			return;
		m_next_sample = now + SAMPLE_US;

#ifndef SIM
		uint32_t sum = 0;

		adc_select_input(m_adc_pin - ADC_BASE_PIN);
		for (unsigned int i = 0; i < ADC_READINGS; i++)
			sum += adc_read();
		m_pin_mv = sum * ADC_REF_MV / (4096 * ADC_READINGS);
		m_mv = (unsigned int)(m_pin_mv * m_ratio);
		m_sense = true;
		m_on = m_mv >= ON_MV;
#endif
	}

	void Power::read_button(uint64_t now)
	{
		if (!m_read.is_valid() || m_pressing || now < m_blank_until)
			return;

		bool down = !m_read.get();
		if (down != m_raw) {
			m_raw = down;
			m_raw_since = now;
		} else if (down != m_button && now - m_raw_since >= DEBOUNCE_US) {
			m_button = down;
			tlog_debug(LogSub_Sys, "power: button %s%s", down ? "down" : "up",
				   down && !m_on ? " (Mac off: not sent over ADB)" : "");
		}
	}

	void Power::report(bool down)
	{
		/* With the keyboard's FIFO full, try again at the next poll */
		if (down != m_reported && m_kbd->power_key(down))
			m_reported = down;
	}

	void Power::press()
	{
		uint64_t now = Tdl::timer_now_us();

		if (m_pressing || m_typing)
			return;
		m_next_sample = 0;
		sample(now);
		m_started = now;
		if (m_on) {
			m_typing = true;
			m_kbd->power_key(true);
			tlog_info(LogSub_Sys, "power: p: Mac on, Power key sent over ADB%s",
				  m_engine->bus_up() ? "" :
				  " (once the bus is up: no polls from the Mac)");
		} else if (m_drive.is_valid()) {
			m_pressing = true;
			m_drive.set(true);
			tlog_info(LogSub_Sys, "power: p: Mac off (%u.%02u V), holding the power "
				  "key", m_mv / 1000, m_mv % 1000 / 10);
		} else {
			tlog_info(LogSub_Sys, "power: p: Mac off (%u.%02u V), and no pin to switch "
				  "it on", m_mv / 1000, m_mv % 1000 / 10);
		}
	}

	void Power::release()
	{
		if (m_drive.is_valid())
			m_drive.set(false);
		m_pressing = false;
	}

	void Power::poll()
	{
		uint64_t now = Tdl::timer_now_us();

		sample(now);

		if (m_pressing && (m_on || now - m_started >= PRESS_MAX_US)) {
			release();
			m_blank_until = now + BLANK_US;
			/* What the button read before doesn't count */
			m_raw_since = m_blank_until;
			tlog_info(LogSub_Sys, "power: key released after %lu ms: %s (%u.%02u V)",
				  (unsigned long)((now - m_started) / 1000),
				  m_on ? "+5 V is there" : "gave up, still no +5 V", m_mv / 1000,
				  m_mv % 1000 / 10);
		}
		if (m_typing && now - m_started >= TYPE_US) {
			m_kbd->power_key(false);
			m_typing = false;
		}

		read_button(now);
		report(m_button && m_on);

		/* On or off, once; out of range with the Mac on, every PRINT_US */
		if (!m_sense)
			return;

		bool odd = m_on && (m_mv < LOW_MV || m_mv > HIGH_MV);

		if (m_on != m_printed_on || (odd && now >= m_next_print)) {
			m_printed_on = m_on;
			m_next_print = now + PRINT_US;
			tlog_info(LogSub_Sys, "ADB +5 V: %u.%02u V (pin %u.%03u V), Mac %s",
				  m_mv / 1000, m_mv % 1000 / 10, m_pin_mv / 1000, m_pin_mv % 1000,
				  m_on ? "on" : "off");
		}
	}

};
