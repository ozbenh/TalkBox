#include "tdl_event_gpio.h"

using namespace Tdl;

Tdl::PolledEventGpio::PolledEventGpio(GPIOPin pin, bool active_high,
				      EventReceiver *target,
				      uint32_t active_type, uint32_t inactive_type,
				      uint32_t debounce_ms,
				      uint32_t long_press_type, uint32_t long_press_ms,
				      uint32_t repeat_delay_ms, uint32_t repeat_ms)
	: EventGpio(pin, active_high, active_type, inactive_type),
	  m_emitter(target),
	  m_debounce_ms(debounce_ms),
	  m_long_press_type(long_press_type),
	  m_long_press_ms(long_press_ms),
	  m_repeat_delay_ms(repeat_delay_ms),
	  m_repeat_ms(repeat_ms),
	  m_next_repeat_ms(0),
	  m_raw_since(TimeStamp::now()),
	  m_raw(false),
	  m_active(false),
	  m_long_sent(false),
	  m_inactive_pending(false)
{
	TDL_ASSERT(!long_press_type || !repeat_delay_ms);
}

/* Every event is sent last: its receiver may destroy this object */
void Tdl::PolledEventGpio::poll()
{
	TimeStamp now = TimeStamp::now();
	bool raw = read_active();

	if (m_inactive_pending) {
		m_inactive_pending = false;
		m_emitter.emit(m_inactive_type, static_cast<EventGpio *>(this));
		return;
	}

	if (raw != m_raw) {
		m_raw = raw;
		m_raw_since = now;
	}

	/* A change that has held long enough */
	if (raw != m_active && m_raw_since.diff_ms(now) >= m_debounce_ms) {
		m_active = raw;
		if (m_active) {
			m_active_since = now;
			m_long_sent = false;
			m_next_repeat_ms = m_repeat_delay_ms;
			if (!m_long_press_type)
				m_emitter.emit(m_active_type, static_cast<EventGpio *>(this));
			return;
		}
		if (m_long_press_type && !m_long_sent) {
			/* A short press: its active event now, the inactive
			 * one on the next pass
			 */
			m_inactive_pending = m_inactive_type != 0;
			m_emitter.emit(m_active_type, static_cast<EventGpio *>(this));
			return;
		}
		if (m_inactive_type)
			m_emitter.emit(m_inactive_type, static_cast<EventGpio *>(this));
		return;
	}

	if (m_active && m_long_press_type && !m_long_sent &&
	    m_active_since.diff_ms(now) >= m_long_press_ms) {
		m_long_sent = true;
		m_emitter.emit(m_long_press_type, static_cast<EventGpio *>(this));
		return;
	}

	/* Autorepeat, counted from this repeat: a late pass delays the
	 * next one rather than sending a burst
	 */
	if (m_active && m_repeat_delay_ms) {
		uint64_t held = m_active_since.diff_ms(now);

		if (held >= m_next_repeat_ms) {
			m_next_repeat_ms = held + m_repeat_ms;
			m_emitter.emit(m_active_type, static_cast<EventGpio *>(this));
		}
	}
}

#if TDL_PLATFORM == TDL_PLATFORM_RP2040 || TDL_PLATFORM == TDL_PLATFORM_SIM
Tdl::InterruptEventGpio::InterruptEventGpio(GPIOPin pin, bool active_high,
					    AsyncEventQueue *queue, unsigned int count,
					    EventReceiver *target,
					    uint32_t active_type, uint32_t inactive_type)
	: InterruptGpio(pin, BOTH_EDGES),
	  EventGpio(pin, active_high, active_type, inactive_type),
	  m_emitter(queue, target, count),
	  m_active(false)
{
	m_active = read_active();
	enable();
}

Tdl::InterruptEventGpio::~InterruptEventGpio()
{
	disable();
}

void Tdl::InterruptEventGpio::handler()
{
	bool active = read_active();

	if (active == m_active)
		return;
	m_active = active;

	uint32_t type = active ? m_active_type : m_inactive_type;
	if (type)
		m_emitter.emit_async(type, static_cast<EventGpio *>(this));
}
#endif
