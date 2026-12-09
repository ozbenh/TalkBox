#include "tdl_async_event.h"

using namespace Tdl;

void Tdl::AsyncEventQueue::poll()
{
	while (SharedQueueNode *n = m_queue.pop()) {
		AsyncEvent *e = static_cast<AsyncEvent *>(n);
		AsyncEventEmitter *emitter = e->m_emitter;
		event_t ev = e->m_ev;

		emitter->give_back(e);
		/* The event is back before the target reads anything: an
		 * emit_async() that still finds no event wrote before this
		 * (its own fence), so the target sees what it wrote
		 */
		std::atomic_thread_fence(std::memory_order_seq_cst);
		emitter->emit(ev);
	}
}

Tdl::AsyncEventEmitter::AsyncEventEmitter(AsyncEventQueue *queue,
					  EventReceiver *target,
					  unsigned int count)
	: EventEmitter(target),
	  m_queue(queue),
	  m_events(new AsyncEvent[count])
#if TDL_DEBUG
	  , m_queued(0)
#endif
{
	for (unsigned int i = 0; i < count; i++) {
		m_events[i].m_emitter = this;
		m_free.push(&m_events[i]);
	}
}

Tdl::AsyncEventEmitter::~AsyncEventEmitter()
{
	/* Some of its events are still queued */
	TDL_ASSERT(m_queued == 0);
	delete [] m_events;
}

bool Tdl::AsyncEventEmitter::emit_async(uint32_t type, event_data_t data)
{
	/* What the caller wrote, before looking for a free event: if none
	 * is back yet, the queue's poll() reads it after giving one back
	 * (its own fence), for the target
	 */
	std::atomic_thread_fence(std::memory_order_seq_cst);
	SharedQueueNode *n = m_free.pop();

	if (!n)
		return false;

	AsyncEvent *e = static_cast<AsyncEvent *>(n);
	e->m_ev.type = type;
	e->m_ev.data = data;
#if TDL_DEBUG
	m_queued++;
#endif
	m_queue->m_queue.push(e);
	return true;
}

void Tdl::AsyncEventEmitter::give_back(AsyncEvent *e)
{
#if TDL_DEBUG
	m_queued--;
#endif
	m_free.push(e);
}
