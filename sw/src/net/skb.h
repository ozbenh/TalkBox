#ifndef __SKB_H
#define __SKB_H

/*
 * Network buffers. An Skb holds one frame, with room in front of it for the headers that
 * the next layer adds. LocalTalk and Wi-Fi use the same Skb, so a frame that one side
 * received can go out on the other side without a copy.
 *
 * Each side owns an SkbPool. The pool's owner allocates from its own poll loop. Anyone
 * frees an Skb, from any context and any core: free() hands it back to its own pool,
 * which puts it back on its free list at the owner's next allocation.
 *
 * Sending is fire and forget. The sender writes the status into the Skb, counts it, and
 * frees it. No callback runs: the protocols above the link handle losses themselves.
 *
 * A receiver and its client share an SkbQueues: the client keeps "armed" topped up with
 * empty Skbs, and the receiver fills one at a time and pushes it on "received".
 *
 * An Skb is on one list at a time: its pool's free list, a queue, or with whoever holds it.
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_list.h"
#include "tdl_shared_queue.h"

class SkbPool;

class Skb : public Tdl::ListNode<Skb>, public Tdl::SharedQueueNode {
	friend class SkbPool;

public:
	/* The largest frame (621 bytes, an EtherTalk frame with its headers) and headroom */
	static const unsigned int SIZE = 656;

	/* What became of a send */
	enum Status {
		Status_Sent,
		Status_Collisions,	/* LocalTalk: 32 collisions */
		Status_Deferrals,	/* LocalTalk: 32 deferrals */
		Status_Reset,		/* the sender restarted while the Skb waited */
		Status_NoRoute,		/* the sender had no link to send it on */
	};

	inline uint8_t *	data()			{ return m_buf + m_off; }
	inline const uint8_t *	data() const		{ return m_buf + m_off; }
	inline unsigned int	len() const		{ return m_len; }
	inline unsigned int	headroom() const	{ return m_off; }
	inline unsigned int	tailroom() const	{ return SIZE - m_off - m_len; }

	/* Empty the Skb, and start its data at off */
	void			reset(unsigned int off);

	/* Make room for n bytes in front of the data, for a header, and return where it
	 * starts
	 */
	uint8_t *		push(unsigned int n);

	/* Remove n bytes, a header, from the front of the data */
	void			pull(unsigned int n);

	/* Add n bytes at the end of the data, and return where they start */
	uint8_t *		put(unsigned int n);

	/* Cut the data down to len bytes: the padding or the FCS off the end */
	void			trim(unsigned int len);

	/* Give the Skb back to its pool, from any context and any core */
	void			free();

	inline SkbPool *	pool() const		{ return m_pool; }

	/* The sender writes it before freeing the Skb */
	Status			status;

	/* What the receiver knew about the frame: for UDP, its source address and port */
	uint32_t		src_ip;
	uint16_t		src_port;

private:
	Skb();

	SkbPool *		m_pool;
	uint16_t		m_off;
	uint16_t		m_len;
	uint8_t			m_buf[SIZE];
};

/*
 * A queue of Skbs, safe across interrupts and cores: any number of producers, one consumer
 * (Tdl::SharedQueue). push() masks the calling core's interrupts while it links the Skb
 * in. An interrupt in the middle of a push would otherwise hide that Skb and the one
 * before it from pop() until the push finished.
 */
class SkbQueue {
public:
	/* From any context */
	void		push(Skb *skb);

	/* Return the oldest Skb, or nullptr. From the one consumer only. */
	inline Skb *	pop()
	{
		return static_cast<Skb *>(m_queue.pop());
	}

private:
	Tdl::SharedQueue m_queue;
};

/* What a receiver fills, and its client reads */
struct SkbQueues {
	SkbQueue	armed;		/* empty Skbs, from the client */
	SkbQueue	received;	/* full ones, from the receiver */
};

/*
 * A fixed set of Skbs, which the constructor allocates. Only the owner's loop calls
 * alloc_rx(), alloc() and available(). The last "reserve" Skbs are for the frames the box
 * builds itself (answers, routing updates), so a flood of received frames never starves
 * them.
 */
class SkbPool {
	friend class Skb;

public:
	SkbPool(unsigned int count, unsigned int reserve);

	/* Return an empty Skb for receiving into, or nullptr if only the reserve is left */
	Skb *		alloc_rx();

	/* Return an empty Skb for a frame the box builds, from the reserve if needed, or
	 * nullptr if there is none
	 */
	Skb *		alloc();

	/* Return how many Skbs are free, the reserve included */
	unsigned int	available();

private:
	/* Move the Skbs that came back since the last call onto the free list */
	void		drain();
	Skb *		get();

	Skb *		m_skbs;
	Tdl::List<Skb>	m_free;
	unsigned int	m_nfree;
	unsigned int	m_reserve;
	SkbQueue	m_returned;
};

#endif /* __SKB_H */
