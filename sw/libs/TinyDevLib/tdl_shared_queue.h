#ifndef _TDL_SHARED_QUEUE_H
#define _TDL_SHARED_QUEUE_H

/*
 * A FIFO safe across interrupts, cores, threads and signal handlers:
 * any number of producers, one consumer.
 *
 * Intrusive and singly linked: what is queued derives from SharedQueueNode,
 * so nothing is allocated, and a node is on at most one queue at a time.
 * Built on C++ atomics. On the RP2040, which has no atomic instructions,
 * the Pico SDK's pico_atomic provides them with a hardware spinlock.
 *
 * push() is an atomic exchange and a store. A producer interrupted
 * between the two leaves the queue briefly cut short: pop() then returns
 * nullptr for what follows, until the producer finishes. A consumer that
 * polls simply gets those nodes on its next poll.
 */

#include <atomic>

#include "tdl_common.h"

namespace Tdl {

	class SharedQueueNode {
		friend class SharedQueue;

	protected:
		SharedQueueNode() : m_next(nullptr) { }

	private:
		std::atomic<SharedQueueNode *> m_next;
	};

#if TDL_PLATFORM != TDL_PLATFORM_RP2040
	/* Safe from a signal handler only if lock free */
	static_assert(std::atomic<SharedQueueNode *>::is_always_lock_free,
		      "SharedQueue needs lock free atomic pointers");
#endif

	class SharedQueue {
	public:
		SharedQueue();

		SharedQueue(const SharedQueue &) = delete;
		SharedQueue & operator = (const SharedQueue &) = delete;

		/* From any context */
		void		push(SharedQueueNode *node);

		/* The oldest node, or nullptr. From the one consumer only */
		SharedQueueNode *	pop();

	private:
		/* Where producers add, and where the consumer takes. The stub
		 * node keeps the queue from ever being empty to the producers.
		 */
		std::atomic<SharedQueueNode *> m_tail;
		SharedQueueNode *	m_head;
		SharedQueueNode	m_stub;
	};
};

#endif /* _TDL_SHARED_QUEUE_H */
