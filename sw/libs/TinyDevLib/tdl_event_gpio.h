#ifndef _TDL_EVENT_GPIO_H
#define _TDL_EVENT_GPIO_H

/*
 * GPIOs that send events when they change: a button, typically.
 *
 * An EventGpio has a GPIO, and the level that means "active" (pressed).
 * It sends the application's active event when the pin becomes active,
 * and its inactive event, if it was given one, when it becomes inactive
 * again. The events' data points to the EventGpio.
 *
 * PolledEventGpio checks the pin on every pass of a poll loop. It can
 * debounce, and send a long press event or repeat its active event.
 *
 * InterruptEventGpio sends async events from the pin's interrupt
 * (InterruptGpio, tdl_interrupt_gpio.h), with no polling and no
 * debouncing. It exists on the Pico and in the simulator.
 */

#include <atomic>

#include "tdl_common.h"
#include "tdl_event.h"
#include "tdl_gpio.h"
#include "tdl_poll.h"
#include "tdl_async_event.h"
#if TDL_PLATFORM == TDL_PLATFORM_RP2040 || TDL_PLATFORM == TDL_PLATFORM_SIM
#include "tdl_interrupt_gpio.h"
#endif

namespace Tdl {

	class EventGpio {
	public:
		virtual ~EventGpio() { }

		/* Active, as last reported */
		virtual bool	is_active() const = 0;

	protected:
		/* Pass 0 as inactive_type to get no event when the pin goes inactive */
		EventGpio(GPIOPin pin, bool active_high, uint32_t active_type,
			  uint32_t inactive_type)
			: m_pin(pin), m_active_type(active_type),
			  m_inactive_type(inactive_type), m_active_high(active_high) { }

		inline bool	read_active() { return m_pin.get() == m_active_high; }

		GPIOPin		m_pin;
		uint32_t	m_active_type;
		uint32_t	m_inactive_type;
		bool		m_active_high;
	};

	/*
	 * Checked on every pass of the poll loop it is attached to.
	 *
	 * - debounce_ms: a change counts once the pin has held its new level
	 *   that long. 0 for no debouncing.
	 * - long_press_type, long_press_ms: once the pin has been active for
	 *   long_press_ms, the long press event is sent instead of the active
	 *   event. The active event then has to wait: it is sent on release,
	 *   if that comes before long_press_ms, and the inactive event (if
	 *   any) on the following pass. long_press_type 0 for none.
	 * - repeat_delay_ms, repeat_ms: autorepeat. Once the pin has been
	 *   active for repeat_delay_ms, the active event is sent again,
	 *   then every repeat_ms while it stays active. repeat_delay_ms 0
	 *   for none. Not with a long press.
	 */
	class PolledEventGpio : public EventGpio, public Poller {
	public:
		PolledEventGpio(GPIOPin pin, bool active_high, EventReceiver *target,
				uint32_t active_type, uint32_t inactive_type = 0,
				uint32_t debounce_ms = 0,
				uint32_t long_press_type = 0, uint32_t long_press_ms = 0,
				uint32_t repeat_delay_ms = 0, uint32_t repeat_ms = 0);

		virtual bool	is_active() const { return m_active; }
		virtual void	poll();

	private:
		EventEmitter	m_emitter;
		uint32_t	m_debounce_ms;
		uint32_t	m_long_press_type;
		uint32_t	m_long_press_ms;
		uint32_t	m_repeat_delay_ms;
		uint32_t	m_repeat_ms;
		/* The next repeat, in ms since m_active_since */
		uint64_t	m_next_repeat_ms;
		TimeStamp	m_raw_since;	/* when the raw level last changed */
		TimeStamp	m_active_since;
		bool		m_raw;		/* raw level: active or not */
		bool		m_active;	/* debounced */
		bool		m_long_sent;
		bool		m_inactive_pending;
	};

#if TDL_PLATFORM == TDL_PLATFORM_RP2040 || TDL_PLATFORM == TDL_PLATFORM_SIM
	/*
	 * Sends its events as async events, from the interrupt on any change
	 * of the pin, to queue; they arrive when the queue is polled. count
	 * is how many can be on the queue at once (see AsyncEventEmitter).
	 * A change while they are all queued is not reported, but
	 * is_active() always gives the level at the last change.
	 *
	 * The caller sets the pin up (pull-up or pull-down) first. The
	 * interrupt is taken by the core that creates the object, and is
	 * enabled from the start (InterruptGpio, both edges).
	 */
	class InterruptEventGpio : public InterruptGpio, public EventGpio {
	public:
		InterruptEventGpio(GPIOPin pin, bool active_high,
				   AsyncEventQueue *queue, unsigned int count,
				   EventReceiver *target,
				   uint32_t active_type, uint32_t inactive_type = 0);
		~InterruptEventGpio();

		virtual bool	is_active() const { return m_active; }

	protected:
		/* Called in interrupt context when the pin changes, to report it */
		virtual void	handler();

	private:
		AsyncEventEmitter	m_emitter;
		std::atomic<bool>	m_active;
	};
#endif
};

#endif /* _TDL_EVENT_GPIO_H */
