#ifndef _TDL_ASYNC_EVENT_H
#define _TDL_ASYNC_EVENT_H

/*
 * Events sent from another context: an interrupt handler, another core,
 * a thread, a signal handler.
 *
 * An AsyncEventEmitter is an EventEmitter that can also emit_async():
 * the event is put on an AsyncEventQueue, and delivered to the emitter's
 * target, by a direct call, when the queue is polled. The application
 * creates the queue and attaches it to a poll loop (one queue per core,
 * say).
 *
 * Each emitter has a fixed number of events, made when it is created,
 * and lent to the queue until they are delivered. When all of its
 * events are queued, emit_async() drops the new one: emitters are
 * throttled by design. One event is enough for "something changed".
 *
 * What the emitting side wrote before emit_async() is seen by the
 * handler of that event; and when emit_async() drops an event, by the
 * handler of one already queued or being delivered. So shared state,
 * written before emit_async(), and read by the handler, is never
 * missed, even with a single event.
 *
 * With TDL_DEBUG, destroying an emitter while some of its events are
 * still queued fails a TDL_ASSERT.
 */

#include <atomic>

#include "tdl_common.h"
#include "tdl_event.h"
#include "tdl_poll.h"
#include "tdl_shared_queue.h"

namespace Tdl {

	class AsyncEventEmitter;
	class AsyncEventQueue;

	/* An event on its way, and the emitter it goes back to */
	class AsyncEvent : private SharedQueueNode {
		friend class AsyncEventEmitter;
		friend class AsyncEventQueue;

		event_t			m_ev;
		AsyncEventEmitter *	m_emitter;
	};

	class AsyncEventQueue : public Poller {
		friend class AsyncEventEmitter;

	public:
		AsyncEventQueue() { }

		/* Deliver the queued events, oldest first. Each goes back to
		 * its emitter before its target gets it, so the target can
		 * emit again.
		 */
		virtual void	poll();

	private:
		SharedQueue	m_queue;
	};

	class AsyncEventEmitter : public EventEmitter {
		friend class AsyncEventQueue;

	public:
		/* count is the number of events that can be queued at once */
		AsyncEventEmitter(AsyncEventQueue *queue, EventReceiver *target,
				  unsigned int count);
		~AsyncEventEmitter();

		/* Queue an event for the target. From any context, but from
		 * one context at a time. Returns false if it was dropped,
		 * all the emitter's events being queued already.
		 */
		bool		emit_async(uint32_t type, event_data_t data = event_data_t());

	private:
		void		give_back(AsyncEvent *e);

		AsyncEventQueue *	m_queue;
		AsyncEvent *		m_events;
		SharedQueue		m_free;
#if TDL_DEBUG
		std::atomic<unsigned int> m_queued;
#endif
	};
};

#endif /* _TDL_ASYNC_EVENT_H */
