#ifndef _TDL_SHARED_FIFO_H
#define _TDL_SHARED_FIFO_H

/*
 * A bounded FIFO of values, safe across interrupts, cores, threads and signal handlers: one
 * producer, one consumer.
 *
 * It copies each value into an array of N + 1 slots; the spare slot tells a full FIFO from an
 * empty one. A full FIFO refuses a value, and the producer decides what to do with it.
 *
 * The producer writes a slot, then publishes it by storing the write index with release; the
 * consumer reads the write index with acquire, reads the slot, then frees it by storing the
 * read index with release. Each index has one writer, so the FIFO needs only atomic loads and
 * stores, no read-modify-write: on the RP2040 it takes no pico_atomic spinlock.
 *
 * How it differs from SharedQueue (tdl_shared_queue.h): SharedQueue links nodes that the
 * producers own, has no bound, and takes any number of producers. SharedFifo holds copies, has
 * a bound, and takes one producer.
 *
 * T must be trivially copyable.
 */

#include <atomic>
#include <type_traits>

#include "tdl_common.h"

namespace Tdl {

	template <typename T, unsigned int N>
	class SharedFifo {
		static_assert(std::is_trivially_copyable<T>::value,
			      "SharedFifo needs a trivially copyable type");
		static_assert(N > 0, "SharedFifo needs room for one value at least");

	public:
		SharedFifo() : m_slots(), m_read(0), m_write(0) { }
		SharedFifo(const SharedFifo &) = delete;
		SharedFifo &operator=(const SharedFifo &) = delete;

		/* The producer's: try_push() copies v in and returns true, or returns false if
		 * the FIFO is full.
		 */
		bool		try_push(const T &v)
		{
			unsigned int w = m_write.load(std::memory_order_relaxed);
			unsigned int next = wrap(w);

			/* Acquire: the consumer is done reading the slot it freed */
			if (next == m_read.load(std::memory_order_acquire))
				return false;
			m_slots[w] = v;
			m_write.store(next, std::memory_order_release);
			return true;
		}

		/* room() tells how many values try_push() would take now. It is exact for the
		 * producer; from elsewhere, the FIFO may change right after.
		 */
		unsigned int	room() const
		{
			unsigned int r = m_read.load(std::memory_order_acquire);
			unsigned int w = m_write.load(std::memory_order_acquire);

			return r > w ? r - w - 1 : N - (w - r);
		}

		/* The consumer's: peek() returns the oldest value, left in the FIFO, or nullptr
		 * if it is empty. The value stays valid until pop().
		 */
		const T *	peek() const
		{
			unsigned int r = m_read.load(std::memory_order_relaxed);

			/* Acquire: the producer wrote the slot before it published it */
			if (r == m_write.load(std::memory_order_acquire))
				return nullptr;
			return &m_slots[r];
		}

		/* pop() drops the oldest value, which must be there */
		void		pop()
		{
			unsigned int r = m_read.load(std::memory_order_relaxed);

			TDL_ASSERT(r != m_write.load(std::memory_order_relaxed));
			m_read.store(wrap(r), std::memory_order_release);
		}

		/* empty() tells whether the FIFO holds nothing. It is exact for the consumer. */
		bool		empty() const
		{
			return m_read.load(std::memory_order_acquire) ==
				m_write.load(std::memory_order_acquire);
		}

	private:
		static inline unsigned int wrap(unsigned int i)	{ return i == N ? 0 : i + 1; }

		T		m_slots[N + 1];
		/* The next slot to read, the consumer's; the next to write, the producer's */
		std::atomic<unsigned int> m_read;
		std::atomic<unsigned int> m_write;
	};
};

#endif /* _TDL_SHARED_FIFO_H */
