#ifndef _TDL_SPINLOCK_H
#define _TDL_SPINLOCK_H

/*
 * A simple spinlock, typically for use between cores
 *
 * class Spinlock         : The basic spinlock
 * class SpinlockGuard    : A helper that holds the lock while it's in scope
 * class SpinlockGuardIrq : The same but masks interrupts locally
 *
 * Note: Avoid using library functions while holding a spinlock, especially
 * on non-pico platforms or when using the simulator. Sim::Lock() can sleep
 * and isn't safe to use within a spinlock.
 *
 * On the Pico this turns into one of the SDK's spinlocks. Those are a finite
 * resource. They are allocated when the Spinlock instance is allocated
 * (from the constructor).
 */

#include <atomic>

#include "tdl_common.h"
#include "tdl_core.h"

#if TDL_PLATFORM == TDL_PLATFORM_RP2040
#include "hardware/sync.h"
#else
#include <thread>
#endif

namespace Tdl {

	class Spinlock {
	public:
		Spinlock(const Spinlock &) = delete;
		Spinlock & operator = (const Spinlock &) = delete;

#if TDL_PLATFORM == TDL_PLATFORM_RP2040
		inline Spinlock()
			: m_num(spin_lock_claim_unused(true)), m_lock(spin_lock_init(m_num)) { }
		inline ~Spinlock()
			{ spin_lock_unclaim(m_num); }

		inline bool	try_lock()	{ return spin_try_lock_unsafe(m_lock); }
		inline void	lock()		{ spin_lock_unsafe_blocking(m_lock); }
		inline void	unlock()	{ spin_unlock_unsafe(m_lock); }
		inline bool	locked() const
			{
				__dmb();
				bool l = is_spin_locked(m_lock);
				__mem_fence_acquire();
				return l;
			}
	private:
		unsigned int	m_num;
		spin_lock_t *	m_lock;
#else
		/* Not the Pico: a plain atomic bool */
		inline Spinlock() { }
		inline ~Spinlock() { }

		inline bool     try_lock()
                          { return !m_locked.exchange(true, std::memory_order_acquire); }
		inline void     lock()
                          {
                                  while (m_locked.exchange(true, std::memory_order_acquire)) {
                                          /* Wait until it looks free before trying again: a load
                                           * keeps the cache line shared, an exchange would take
                                           * it from the holder
                                           */
					  unsigned int spins = 0;                  
                                          while (m_locked.load(std::memory_order_relaxed)) {
                                                  /* Its holder may have been put to sleep */
                                                  if (++spins > 100) {
                                                          std::this_thread::yield();
							  spins = 0;
						  }
                                          }  
                                  }               
                          }
                  inline void     unlock()
                          { m_locked.store(false, std::memory_order_release); }
                  inline bool     locked() const
                          {
                                  std::atomic_thread_fence(std::memory_order_seq_cst);
				  return m_locked.load(std::memory_order_acquire);
			  }
          private:
                  std::atomic<bool>       m_locked { false };
                  static_assert(std::atomic<bool>::is_always_lock_free);
#endif
	};

	class SpinlockGuard {
	public:
		inline SpinlockGuard(Spinlock *lock)
			: m_lock(lock)
			{ m_lock->lock(); }
		inline ~SpinlockGuard()
			{ m_lock->unlock(); }

		SpinlockGuard(const SpinlockGuard &) = delete;
		SpinlockGuard & operator = (const SpinlockGuard &) = delete;

	private:
		Spinlock *		m_lock;
	};

	class SpinlockGuardIrq {
	public:
		inline SpinlockGuardIrq(Spinlock *lock)
			: m_lock(lock), m_state(Core::mask())
			{ m_lock->lock(); }
		inline ~SpinlockGuardIrq()
			{ m_lock->unlock(); Core::unmask(m_state); }

		SpinlockGuardIrq(const SpinlockGuardIrq &) = delete;
		SpinlockGuardIrq & operator = (const SpinlockGuardIrq &) = delete;

	private:
		Spinlock *		m_lock;
		Core::irq_state_t	m_state;
	};
};

#endif /* _TDL_SPINLOCK_H */
