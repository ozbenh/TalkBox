#ifndef _TDL_SHARED_WORD_H
#define _TDL_SHARED_WORD_H

/*
 * A 32-bit word shared between cores, interrupts, threads or signal
 * handlers: flags, small fields, counters, a mailbox, each side owning
 * or changing what it is meant to.
 *
 * It holds a T: a 32-bit integer by default, or a small struct of
 * bitfields, so that fields have names. T must be trivially copyable and
 * fit in 32 bits (both checked at compile time).
 *
 * It is read with a plain atomic load (the polling path: one load), and
 * changed only by atomic read-modify-writes: update() (a function
 * changes a copy of the value; retried if the other side changed it
 * meanwhile), exchange() and compare_exchange(). There is no assignment
 * and no store, so a change
 * made at the same time by the other side is never overwritten. Not
 * copyable either: a copy would be a different word.
 *
 * The storage is a std::atomic<uint32_t>, the same on every platform
 * whatever T is; T goes in and out through a union with a uint32_t
 * (type-punning through a union, which GCC and Clang document as
 * supported), the bits T doesn't use always 0. Bitfields are laid out
 * as the compiler chooses: fine between the cores of one program, not
 * for anything stored or exchanged between builds.
 *
 * Built on C++ atomics, like SharedQueue. On the RP2040, which has no
 * atomic instructions, the Pico SDK's pico_atomic provides them with a
 * hardware spinlock.
 *
 * The memory order is relaxed by default, which is right for values that
 * stand on their own. A value that publishes data held elsewhere is
 * changed with release and read with acquire.
 *
 * SharedBits is a SharedWord of 32 flags, with bit operations. Each one
 * is a single atomic read-modify-write of the word (a fetch_or or a
 * fetch_and), rather than an update() that may be retried.
 */

#include <atomic>
#include <cstdint>
#include <type_traits>

#include "tdl_common.h"

namespace Tdl {

	template <typename T = uint32_t>
	class SharedWord {
		static_assert(std::is_trivially_copyable<T>::value,
			      "SharedWord needs a trivially copyable type");
		static_assert(sizeof(T) <= sizeof(uint32_t),
			      "SharedWord's type doesn't fit in its 32-bit word");

	public:
		explicit SharedWord(T initial = T()) : m_v(to_raw(initial)) { }
		SharedWord(const SharedWord &) = delete;
		SharedWord &operator=(const SharedWord &) = delete;

		inline T	load(std::memory_order order = std::memory_order_relaxed) const
			{ return from_raw(m_v.load(order)); }

		/* fn(T &) changes a copy of the value, which then replaces it,
		 * unless the other side changed it meanwhile: then fn runs
		 * again on the new value. fn may run several times: no side
		 * effects. Returns the value before.
		 */
		template <typename F>
		T		update(F fn, std::memory_order order = std::memory_order_relaxed)
		{
			uint32_t old = m_v.load(std::memory_order_relaxed);
			uint32_t next;

			do {
				T v = from_raw(old);
				fn(v);
				next = to_raw(v);
			} while (!m_v.compare_exchange_weak(old, next, order,
							    failure_order(order)));
			return from_raw(old);
		}

		/* value in, the value before out */
		inline T	exchange(T value, std::memory_order order = std::memory_order_relaxed)
			{ return from_raw(m_v.exchange(to_raw(value), order)); }

		/* value in only if the word holds expected; whether it did */
		inline bool	compare_exchange(T expected, T value,
					 std::memory_order order = std::memory_order_relaxed)
		{
			uint32_t e = to_raw(expected);

			return m_v.compare_exchange_strong(e, to_raw(value), order,
							   failure_order(order));
		}

	private:
		union Bits {
			T		v;
			uint32_t	raw;
		};

		static inline T	from_raw(uint32_t raw)
		{
			Bits b;

			b.raw = raw;
			return b.v;
		}

		/* The bits T doesn't use are 0, so that the same value is
		 * always the same word
		 */
		static inline uint32_t to_raw(const T &v)
		{
			Bits b;

			b.raw = 0;
			b.v = v;
			return b.raw;
		}

		/* Pick the failure order of a compare-exchange. A failure only
		 * does a load, so release isn't allowed there
		 */
		static constexpr std::memory_order failure_order(std::memory_order order)
		{
			return order == std::memory_order_release ? std::memory_order_relaxed :
			       order == std::memory_order_acq_rel ? std::memory_order_acquire :
			       order;
		}

	protected:
		/* SharedBits works on the word directly */
		std::atomic<uint32_t> m_v;
	};

	/* Bits are numbered from 0, the least significant, to 31 */
	class SharedBits : public SharedWord<uint32_t> {
	public:
		explicit SharedBits(uint32_t initial = 0) : SharedWord<uint32_t>(initial) { }

		inline bool	read_bit(unsigned int n,
					 std::memory_order order = std::memory_order_relaxed) const
			{ return load(order) & bit(n); }

		inline void	set_bit(unsigned int n,
					std::memory_order order = std::memory_order_relaxed)
			{ m_v.fetch_or(bit(n), order); }

		inline void	clear_bit(unsigned int n,
					  std::memory_order order = std::memory_order_relaxed)
			{ m_v.fetch_and(~bit(n), order); }

		/* Set or clear the bit, and return what it was before */
		inline bool	test_and_set_bit(unsigned int n,
						 std::memory_order order = std::memory_order_relaxed)
			{ return m_v.fetch_or(bit(n), order) & bit(n); }

		inline bool	test_and_clear_bit(unsigned int n,
						   std::memory_order order = std::memory_order_relaxed)
			{ return m_v.fetch_and(~bit(n), order) & bit(n); }

	private:
		static inline uint32_t bit(unsigned int n)
		{
			TDL_ASSERT(n < 32);
			return 1u << n;
		}
	};

#if TDL_PLATFORM != TDL_PLATFORM_RP2040
	/* Safe from a signal handler only if lock free */
	static_assert(std::atomic<uint32_t>::is_always_lock_free,
		      "SharedWord needs lock free atomic words");
#endif
};

#endif /* _TDL_SHARED_WORD_H */
