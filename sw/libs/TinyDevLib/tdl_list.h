#ifndef _TDL_LIST_H
#define _TDL_LIST_H

/*
 * Intrusive doubly linked list. The links live in the objects, which
 * derive from ListNode, so adding and removing never allocates and can't
 * fail:
 *
 *	class Device : public Tdl::ListNode<Device> { ... };
 *
 *	Tdl::List<Device> devices;
 *	devices.add_tail(dev);
 *	for (Device &d : devices)
 *		...
 *
 * An object on several lists at once derives from one ListNode per list,
 * told apart by a tag type:
 *
 *	struct ByName {};
 *	class Device : public Tdl::ListNode<Device>,
 *		       public Tdl::ListNode<Device, ByName> { ... };
 *	Tdl::List<Device, ByName> by_name;
 *
 * The object's own unlink() and linked() are then ambiguous; use
 * Tdl::unlink<ByName>(dev) and Tdl::linked<ByName>(dev), or
 * Tdl::unlink(dev) for the list without a tag.
 *
 * An object is on at most one list per ListNode: remove it before adding
 * it to another. It leaves its list when it is destroyed. No RTTI: the
 * list gets back to the object with a static_cast.
 *
 * The list doesn't own the objects: destroying a list just empties it.
 *
 * Built with TDL_DEBUG, the links are checked as they are used: adding an
 * object that is already on a list, or links that don't point back at
 * each other, fail a TDL_ASSERT.
 */

#include "tdl_common.h"

namespace Tdl {

	template <class T, class Tag> class List;

	template <class T, class Tag = void>
	class ListNode {
		friend class List<T, Tag>;

	public:
		/* On a list ? */
		inline bool	linked() const { return m_next != nullptr; }

		/* Leave the list it is on, if any */
		inline void	unlink()
			{
				check();
				if (!m_next)
					return;
				m_prev->m_next = m_next;
				m_next->m_prev = m_prev;
				m_next = m_prev = nullptr;
			}

	protected:
		ListNode() : m_next(nullptr), m_prev(nullptr) { }
		/* Copying a node doesn't put the copy on any list */
		ListNode(const ListNode &) : m_next(nullptr), m_prev(nullptr) { }
		ListNode & operator = (const ListNode &) { return *this; }
		~ListNode() { unlink(); }

	private:
		/* Check the links: both nullptr when not on a list, otherwise
		 * both neighbours point back to us
		 */
		inline void	check() const
			{
				TDL_ASSERT((m_next == nullptr) == (m_prev == nullptr));
				TDL_ASSERT(!m_next || (m_next->m_prev == this &&
						       m_prev->m_next == this));
			}

		ListNode *	m_next;
		ListNode *	m_prev;
	};

	template <class T, class Tag = void>
	class List {
		typedef ListNode<T, Tag> Node;

	public:
		/* Iteration. The current object may be removed from the list
		 * during the iteration, others may not.
		 */
		class iterator {
		public:
			inline T &	operator * () const
				{ return *static_cast<T *>(m_cur); }
			inline T *	operator -> () const
				{ return static_cast<T *>(m_cur); }
			inline iterator & operator ++ ()
				{ m_cur = m_next; m_next = m_cur->m_next; return *this; }
			inline bool	operator == (const iterator &i) const
				{ return m_cur == i.m_cur; }
			inline bool	operator != (const iterator &i) const
				{ return m_cur != i.m_cur; }

		private:
			friend class List;
			iterator(Node *n) : m_cur(n), m_next(n->m_next) { }

			Node *	m_cur;
			Node *	m_next;
		};

		List()	{ m_head.m_next = m_head.m_prev = &m_head; }
		~List()	{ while (!empty()) m_head.m_next->unlink(); }

		List(const List &) = delete;
		List & operator = (const List &) = delete;

		inline bool	empty() const { return m_head.m_next == &m_head; }

		/* Counts them */
		unsigned int	size() const
			{
				unsigned int n = 0;
				for (const Node *i = m_head.m_next; i != &m_head; i = i->m_next)
					n++;
				return n;
			}

		/* First and last objects, nullptr if empty */
		inline T *	head()	{ return to_obj(m_head.m_next); }
		inline T *	tail()	{ return to_obj(m_head.m_prev); }

		/* Neighbours of obj, which must be on this list, nullptr at
		 * the ends
		 */
		inline T *	next(T *obj)
			{ return to_obj(linked_node(obj)->m_next); }
		inline T *	prev(T *obj)
			{ return to_obj(linked_node(obj)->m_prev); }

		/* obj is the first (head) or last (tail) object of this list */
		inline bool	is_head(const T *obj) const
			{ return m_head.m_next == static_cast<const Node *>(obj); }
		inline bool	is_tail(const T *obj) const
			{ return m_head.m_prev == static_cast<const Node *>(obj); }

		inline void	add_head(T *obj)	{ insert_after(&m_head, obj); }
		inline void	add_tail(T *obj)	{ insert_after(m_head.m_prev, obj); }

		/* Remove the first object and return it, nullptr if empty */
		inline T *	remove_head()
			{
				T *obj = head();
				return obj ? remove(obj) : nullptr;
			}

		/* Stack: push() adds at the head, pop() takes from the head */
		inline void	push(T *obj)	{ add_head(obj); }
		inline T *	pop()		{ return remove_head(); }

		/* Remove from this list and return it, nullptr if it wasn't on
		 * a list. Like the object's unlink(), which is ambiguous when it
		 * is on several kinds of lists.
		 */
		static inline T * remove(T *obj)
			{
				Node *n = obj;

				if (!n->linked())
					return nullptr;
				n->unlink();
				return obj;
			}

		inline iterator	begin()	{ return iterator(m_head.m_next); }
		inline iterator	end()	{ return iterator(&m_head); }

	private:
		static inline Node * linked_node(T *obj)
			{
				Node *n = obj;

				n->check();
				TDL_ASSERT(n->m_next);
				return n;
			}

		inline T *	to_obj(Node *n)
			{ return n == &m_head ? nullptr : static_cast<T *>(n); }

		inline void	insert_after(Node *pos, T *obj)
			{
				Node *n = obj;

				/* Already on a list */
				TDL_ASSERT(!n->m_next && !n->m_prev);
				pos->check();
				n->m_prev = pos;
				n->m_next = pos->m_next;
				pos->m_next->m_prev = n;
				pos->m_next = n;
			}

		/* The list head. In an empty list it points to itself */
		Node	m_head;
	};

	/* Leave the list of kind Tag that obj is on, if any: unlink(obj)
	 * for the list without a tag, unlink<Tag>(obj) for another
	 */
	template <class Tag = void, class T>
	inline void unlink(T *obj)
	{
		static_cast<ListNode<T, Tag> *>(obj)->unlink();
	}

	/* On a list of kind Tag ? */
	template <class Tag = void, class T>
	inline bool linked(const T *obj)
	{
		return static_cast<const ListNode<T, Tag> *>(obj)->linked();
	}
};

#endif /* _TDL_LIST_H */
