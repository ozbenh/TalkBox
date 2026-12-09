#ifndef _TDL_EVENT_H
#define _TDL_EVENT_H

/*
 * Events: something happened (a button was pressed, a timer ran out...),
 * delivered to a receiver.
 *
 * Event types and their data are the application's to define: the
 * application gives the type when it creates whatever sends the event.
 *
 * Events are delivered by direct calls: EventEmitter::emit() calls the
 * receiver's event() and returns when it has been handled. There is no
 * queue.
 *
 * A receiver that doesn't handle an event can pass it "up", to another
 * receiver it was given. The page stack, for example, gives an event to
 * the top page, which may pass it up to the application.
 *
 * Built with TDL_DEBUG, every emitter is on a list, and destroying a
 * receiver that an emitter still targets fails a TDL_ASSERT.
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_list.h"

namespace Tdl {

	/* An event's data: a pointer or a 32-bit value, which one being
	 * for the event's type to say
	 */
	union event_data_t {
		void *		ptr;
		uint32_t	u32;

		event_data_t() : ptr(nullptr) { }
		event_data_t(void *p) : ptr(p) { }
		event_data_t(uint32_t v) : u32(v) { }
	};

	/* An event. type and data are the application's to define */
	typedef struct {
		uint32_t	type;
		event_data_t	data;
	} event_t;

	class EventReceiver {
	public:
		/* Handle an event. Returns true if it was handled. By default
		 * the event is passed up.
		 */
		virtual bool	event(const event_t &ev) { return pass_up(ev); }

		/* Where unhandled events go, nullptr for nowhere */
		inline void	set_up(EventReceiver *up)	{ m_up = up; }
		inline EventReceiver *up() const		{ return m_up; }

	protected:
		EventReceiver(EventReceiver *up = nullptr) : m_up(up) { }
		virtual ~EventReceiver();

		/* Give the event to the receiver up, if any */
		inline bool	pass_up(const event_t &ev)
			{ return m_up ? m_up->event(ev) : false; }

	private:
		EventReceiver *	m_up;
	};

	/* What sends events to a receiver, the target. Anything that sends
	 * events holds one, rather than a pointer to the receiver, so that
	 * debug builds can check that no receiver goes away while it is
	 * still a target.
	 */
	class EventEmitter
#if TDL_DEBUG
		: private ListNode<EventEmitter>
#endif
	{
		friend class EventReceiver;
#if TDL_DEBUG
		friend class List<EventEmitter>;
#endif

	public:
		EventEmitter(EventReceiver *target = nullptr);

		EventEmitter(const EventEmitter &) = delete;
		EventEmitter & operator = (const EventEmitter &) = delete;

		inline void	set_target(EventReceiver *target) { m_target = target; }
		inline EventReceiver *target() const	{ return m_target; }

		/* Send an event to the target. Returns true if it was
		 * handled, false if not or if there is no target.
		 */
		inline bool	emit(const event_t &ev) const
			{ return m_target ? m_target->event(ev) : false; }
		inline bool	emit(uint32_t type, event_data_t data = event_data_t()) const
			{ return emit(event_t { type, data }); }

	private:
		EventReceiver *	m_target;
	};
};

#endif /* _TDL_EVENT_H */
