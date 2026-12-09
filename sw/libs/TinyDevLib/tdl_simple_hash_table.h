#ifndef _TDL_SIMPLE_HASH_TABLE_H
#define _TDL_SIMPLE_HASH_TABLE_H

/*
 * A small hash table of fixed size, which never allocates: 32-bit keys to values of
 * type V, for caches such as an address to another address.
 *
 *	struct Addr { uint32_t ip; uint16_t port; };
 *	Tdl::SimpleHashTable<Addr, 32> nodes;
 *
 *	Addr *a = nodes.insert(node);	// nullptr when full
 *	if (a)
 *		a->ip = ip;
 *	a = nodes.find(node);		// nullptr if absent
 *
 * Key 0 marks an empty slot: the caller never stores it, and packs its key so that 0
 * never occurs.
 *
 * SLOTS, a power of two, sets the size. The table keeps SPARE slots empty, a sixteenth of
 * SLOTS unless the caller says otherwise, and at least one, since a lookup for a missing
 * key stops at an empty slot. So it holds at most MAX keys, SLOTS - SPARE. When it holds
 * MAX, insert() fails, and the caller makes room, for example by removing the entry it
 * used least recently.
 *
 * The table uses open addressing with linear probing: each key goes in its home slot, or
 * in the next empty one after it. A multiplicative (Fibonacci) hash spreads keys that come
 * in runs, such as consecutive IDs, so a lookup that finds its key usually reads one or two
 * slots, even in a full table. A lookup for a missing key reads up to the next empty slot:
 * in a full table with a sixteenth of the slots empty, about 9 slots of 64 on average, and
 * half the slots with a single one empty. remove() moves the entries that follow back into
 * the hole (backward-shift deletion), so the table needs no tombstones.
 *
 * Only one thread uses a table: it has no locking.
 */

#include <cstdint>

namespace Tdl {

	template <typename V, unsigned int SLOTS, unsigned int SPARE = (SLOTS >= 16 ? SLOTS / 16 : 1)>
	class SimpleHashTable {
		static_assert(SLOTS >= 2 && (SLOTS & (SLOTS - 1)) == 0, "SLOTS must be a power of two");
		static_assert(SPARE >= 1 && SPARE < SLOTS, "SPARE must leave a slot empty and one in use");

	public:
		static const unsigned int MAX = SLOTS - SPARE;

		SimpleHashTable()		{ clear(); }

		/* Remove every entry */
		void clear()
		{
			for (unsigned int i = 0; i < SLOTS; i++)
				m_slots[i].key = 0;
			m_count = 0;
		}

		inline unsigned int count() const	{ return m_count; }

		/* Return key's value, or nullptr if the table doesn't hold key */
		V *find(uint32_t key)
		{
			for (unsigned int i = home(key);; i = (i + 1) & MASK) {
				if (m_slots[i].key == key)
					return &m_slots[i].value;
				if (m_slots[i].key == 0)
					return nullptr;
			}
		}

		inline const V *find(uint32_t key) const
		{
			return const_cast<SimpleHashTable *>(this)->find(key);
		}

		/* Return key's value, and add key with a value of V() if the table doesn't hold it
		 * yet. Return nullptr if the table holds MAX keys and not this one. If added isn't
		 * nullptr, set it to whether the key is new.
		 */
		V *insert(uint32_t key, bool *added = nullptr)
		{
			unsigned int i;

			for (i = home(key); m_slots[i].key; i = (i + 1) & MASK) {
				if (m_slots[i].key == key) {
					if (added)
						*added = false;
					return &m_slots[i].value;
				}
			}
			if (m_count == MAX)
				return nullptr;
			m_slots[i].key = key;
			m_slots[i].value = V();
			m_count++;
			if (added)
				*added = true;
			return &m_slots[i].value;
		}

		/* Remove key, and return whether the table held it */
		bool remove(uint32_t key)
		{
			for (unsigned int i = home(key); m_slots[i].key; i = (i + 1) & MASK) {
				if (m_slots[i].key == key) {
					remove_at(i);
					return true;
				}
			}
			return false;
		}

		/* Call f(key, value) for each entry */
		template <typename F>
		void for_each(F f)
		{
			for (unsigned int i = 0; i < SLOTS; i++) {
				if (m_slots[i].key)
					f(m_slots[i].key, m_slots[i].value);
			}
		}

		/* Call f(key, value) for each entry, and remove the entries for which it returns
		 * true. It may see an entry twice: f must give the same answer each time.
		 */
		template <typename F>
		void remove_if(F f)
		{
			unsigned int i = 0;

			while (i < SLOTS) {
				/* remove_at() can move a later entry into slot i: look at it again */
				if (m_slots[i].key && f(m_slots[i].key, m_slots[i].value))
					remove_at(i);
				else
					i++;
			}
		}

	private:
		static const unsigned int MASK = SLOTS - 1;

		static constexpr unsigned int bits(unsigned int n)
		{
			return n == 1 ? 0 : 1 + bits(n >> 1);
		}

		/* The key's home slot: the top bits of the key times 2^32 divided by the golden
		 * ratio, which differ for nearby keys
		 */
		static inline unsigned int home(uint32_t key)
		{
			return (key * 2654435769u) >> (32 - bits(SLOTS));
		}

		/* Empty slot i. Then move back into the hole each following entry whose home comes
		 * at or before the hole, so that its lookup still reaches it.
		 */
		void remove_at(unsigned int i)
		{
			unsigned int j = i;

			for (;;) {
				j = (j + 1) & MASK;
				if (m_slots[j].key == 0)
					break;
				unsigned int h = home(m_slots[j].key);
				if (((j - h) & MASK) >= ((j - i) & MASK)) {
					m_slots[i] = m_slots[j];
					i = j;
				}
			}
			m_slots[i].key = 0;
			m_count--;
		}

		struct Slot {
			uint32_t	key;
			V		value;
		};

		Slot		m_slots[SLOTS];
		unsigned int	m_count;
	};

} /* namespace Tdl */

#endif /* _TDL_SIMPLE_HASH_TABLE_H */
