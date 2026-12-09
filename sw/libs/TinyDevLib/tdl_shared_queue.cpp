/*
 * The intrusive multi-producer single-consumer queue described by
 * Dmitry Vyukov (1024cores.net).
 */
#include "tdl_shared_queue.h"

using namespace Tdl;

Tdl::SharedQueue::SharedQueue()
	: m_tail(&m_stub), m_head(&m_stub)
{
}

void Tdl::SharedQueue::push(SharedQueueNode *node)
{
	node->m_next.store(nullptr, std::memory_order_relaxed);
	SharedQueueNode *prev = m_tail.exchange(node, std::memory_order_acq_rel);
	/* Until this store, the consumer can't see node, nor what follows */
	prev->m_next.store(node, std::memory_order_release);
}

SharedQueueNode *Tdl::SharedQueue::pop()
{
	SharedQueueNode *head = m_head;
	SharedQueueNode *next = head->m_next.load(std::memory_order_acquire);

	/* Step over the stub */
	if (head == &m_stub) {
		if (!next)
			return nullptr;
		m_head = next;
		head = next;
		next = next->m_next.load(std::memory_order_acquire);
	}
	if (next) {
		m_head = next;
		return head;
	}

	/* head looks like the last node. If it isn't the tail, a push is
	 * half way: come back later.
	 */
	if (m_tail.load(std::memory_order_acquire) != head)
		return nullptr;

	/* It is the last node: put the stub behind it so it can be taken */
	push(&m_stub);
	next = head->m_next.load(std::memory_order_acquire);
	if (next) {
		m_head = next;
		return head;
	}
	return nullptr;
}
