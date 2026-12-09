#ifndef _TDL_SHARED_RING_H
#define _TDL_SHARED_RING_H

/*
 * A ring of variable-length records, safe across interrupts, cores, threads and signal
 * handlers: any number of producers, and any number of readers.
 *
 * Producers add records at the tail. When the ring is full, a producer drops the oldest
 * records first, from the head, as a read would. So the ring always keeps the newest records,
 * and a producer never waits for a reader.
 *
 * Each record carries a sequence number, one more than the record before it. A reader keeps
 * its own place in a Cursor: the sequence number of the next record it wants, and where that
 * record is. The ring keeps no readers' places: a reader that falls behind finds its record
 * dropped, and the gap in sequence numbers says how many it missed.
 *
 * A record starts on a 4-byte boundary, with a header of 8 bytes: its length and its sequence
 * number. A record never wraps around the end of the buffer: when the space up to the end is
 * too small, a wrap marker fills it, and the record starts at the beginning.
 *
 * One spinlock, with interrupts masked, guards the places, as producers move the head when
 * they drop records. A producer holds it only to reserve its record's space: it copies the
 * data in after letting go, then marks the record complete. A reader holds it while it copies
 * a record out, and stops at a record that isn't complete yet. A producer never drops a record
 * that isn't complete: if the oldest one still is (the ring went all the way round while its
 * producer copied), the new record is refused and counted in refused().
 *
 * Lock-free producers are a possible refinement: reservations by compare-and-swap, with
 * readers that check a record after copying it. The RP2040's atomics take a spinlock with
 * interrupts masked anyway.
 */

#include <atomic>
#include <cstdint>

#include "tdl_common.h"
#include "tdl_spinlock.h"

namespace Tdl {

	class SharedRing {
	public:
		/* A reader's place: the next record it wants */
		struct Cursor {
			uint32_t	seq;
			uint32_t	offset;
		};

		/* The ring in buf, of size bytes: a multiple of 4, at most 64 kB */
		SharedRing(void *buf, unsigned int size);

		SharedRing(const SharedRing &) = delete;
		SharedRing & operator = (const SharedRing &) = delete;

		/* The longest record push() takes, a quarter of the ring */
		inline unsigned int max_len() const	{ return m_size / 4 - HEADER; }

		/* Add a record of a's alen bytes followed by b's blen bytes, from any context.
		 * Drop the oldest records to make room. Return false, adding nothing, if the
		 * record is longer than max_len(), or if the oldest record isn't complete yet.
		 */
		bool		push(const void *a, unsigned int alen, const void *b,
				     unsigned int blen);

		/* Set c at the oldest record, or at the end, to read only the records added
		 * from now on
		 */
		void		cursor_head(Cursor *c);
		void		cursor_tail(Cursor *c);

		/* Copy the record at c into buf, max bytes at most, move c past it, and return
		 * its whole length, or -1 if there is none, or it isn't complete yet. If records
		 * were dropped before c got to them, c moves to the oldest one left, and *lost
		 * grows by how many.
		 */
		int		read(Cursor *c, void *buf, unsigned int max, uint32_t *lost);

		/* How many records push() refused as the oldest one wasn't complete */
		inline uint32_t	refused() const
			{ return m_refused.load(std::memory_order_relaxed); }

	private:
		static const unsigned int HEADER = 8;

		struct Header {
			uint16_t	len;	/* the data's, without the header */
			uint8_t		wrap;	/* a wrap marker: go on at the beginning */
			uint8_t		done;	/* complete: its data is all in */
			uint32_t	seq;
		};

		static inline unsigned int span(unsigned int len)
		{
			return (HEADER + len + 3) & ~3u;
		}

		inline Header *	at(unsigned int offset)
		{
			return (Header *)(m_buf + offset);
		}

		bool		drop_head();
		bool		make_room(unsigned int n);
		unsigned int	skip_wrap(unsigned int offset);

		Spinlock	m_lock;
		uint8_t *	m_buf;
		unsigned int	m_size;
		unsigned int	m_head;		/* the oldest record, or a wrap marker */
		unsigned int	m_tail;		/* where the next record goes */
		unsigned int	m_used;		/* bytes from the head to the tail */
		uint32_t	m_head_seq;	/* the oldest record's */
		uint32_t	m_tail_seq;	/* the next record's */
		std::atomic<uint32_t> m_refused;	/* changed with the lock held */
	};
};

#endif /* _TDL_SHARED_RING_H */
