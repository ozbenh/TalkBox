#ifndef __LT_ENGINE_H
#define __LT_ENGINE_H

/*
 * The LocalTalk Engine: LLAP on the serial port, for the code above it (the LToUDP bridge,
 * the NAT). It owns the receiver and the sender, and runs on whichever core starts it
 * (placement.h): its interrupts are that core's, and its polling that core's loop's.
 *
 * Its two states:
 * - Idle: the Engine looks for the pair the Mac sends on. Rx listens to one pair at a
 *   time, switching while the line is quiet, and the Deframer only counts good frames.
 *   The first good frame picks the pair. The Engine sends nothing.
 * - Active: the Engine listens to that pair and drives the other. It answers RTS and ENQ
 *   from the receive interrupt for the node IDs in its answer set, receives the data
 *   packets for them into Skbs, sends packets with Inside AppleTalk's access rules, and
 *   claims a node ID of its own when asked to.
 *
 * A forced cable setting skips Idle. When a few directed dialogs fail in a row and the
 * Engine hears nothing from the Mac meanwhile, an Engine in Cable_Auto goes back to Idle:
 * someone may have turned the cable around.
 *
 * Sends are fire and forget: the Engine writes the status into the Skb, counts it, and
 * frees it. The Engine receives packets into Skbs from the client's armed queue: when the
 * queue is empty, it answers no RTS (the sender tries again later) and drops what comes.
 *
 * The other cores may call set_cable(), claim(), answer(), deliver_control(), send(),
 * and read the state; the Engine picks the requests up in its poll.
 */

#include <atomic>
#include <cstdint>

#include "tdl_common.h"
#include "tdl_poll.h"
#include "tdl_shared_fifo.h"

#include "net/skb.h"
#include "frame.h"
#include "rx.h"
#include "tx.h"

namespace Lt {

	/* What the Engine did with a burst, for the log */
	enum BurstWhat {
		What_None,		/* nothing: not for us, or a lone edge */
		What_Detect,		/* Idle: the Engine counted it for the pair */
		What_Bad,		/* a bad frame, or a wrong length */
		What_Cts,		/* the Engine answered with a CTS */
		What_Ack,		/* the Engine answered with an ACK */
		What_Data,		/* our dialog's CTS: the data went out */
		What_Received,		/* on the received queue */
		What_NoSkb,		/* for us, but the client had armed no Skb */
		What_Busy,		/* for us, but the sender was busy */
	};

	/* A burst, as the Engine saw it */
	struct BurstLog {
		uint64_t	start;		/* us */
		uint32_t	length;		/* us */
		uint8_t		pair;
		uint8_t		hdr[3];		/* the last frame's */
		uint16_t	len;		/* the last frame's, FCS included */
		uint8_t		frames;		/* the good ones */
		bool		good;		/* the last frame */
		bool		aborted;
		uint8_t		what;		/* BurstWhat */
	};

	class Engine : public Tdl::Poller {
	public:
		enum State {
			State_Idle,		/* looking for the Mac's pair */
			State_Active,
		};
		enum Cable {
			Cable_Auto,
			Cable_Straight,		/* the Mac sends on pair A */
			Cable_Crossed,		/* on pair B */
		};

		/* The receivers' pins, pair A's and pair B's, and the sender's first of
		 * three: the data, then the enables of A and B
		 */
		struct Pins {
			unsigned int	rxa;
			unsigned int	rxb;
			unsigned int	txd;
		};

		/* The Engine puts each packet it receives at this offset in its Skb, for
		 * the headers that the other side adds
		 */
		static const unsigned int RX_OFFSET = 32;
		/* The bursts the log keeps for its reader */
		static const unsigned int LOG = 64;

		struct Stats {
			uint32_t	bursts, frames, bad, no_skb, received;
			uint32_t	sent, collisions, deferrals, failed, no_route;
			uint32_t	log_lost;
		};

		Engine();

		/* Start the Engine on the calling core, in Cable_Auto, before that core's
		 * flash guard if it has one
		 */
		void		start(Tdl::PollLoop *loop, const Pins *pins);

		/* Change the cable setting, from any core. The Engine restarts: it drops
		 * what waits to go out, and claims its node ID again.
		 */
		void		set_cable(Cable cable);

		/* From any core */
		inline State	state() const	{ return (State)m_pub_state.load(); }
		/* Return the pair the Mac sends on, or -1 while Idle */
		inline int	pair() const	{ return m_pub_pair.load(); }
		/* Return the Engine's own node ID, 0 until it has claimed one */
		inline uint8_t	node() const	{ return m_pub_node.load(); }

		/* Claim a node ID in [lo, hi], trying hint first, from any core. The Engine
		 * claims it each time it goes Active.
		 */
		void		claim(uint8_t lo, uint8_t hi, uint8_t hint);

		/* Answer RTS and ENQ for node, besides the Engine's own ID, or stop, from
		 * any core
		 */
		void		answer(uint8_t node, bool on);

		/* Put the ENQs and ACKs that the Engine hears on the received queue too, as
		 * 3-byte packets, or stop, from any core
		 */
		void		deliver_control(bool on);

		/* The client keeps "armed" topped up with empty Skbs; the Engine pushes on
		 * "received" each packet for the answer set or the broadcast address, the
		 * LLAP header first, the FCS gone, at RX_OFFSET
		 */
		inline SkbQueues *rx_queues()	{ return &m_rxq; }

		/* Send skb, an LLAP packet from its header on, from any core. The Engine
		 * sends a data packet with RTS and CTS, or with an RTS to 255 for a
		 * broadcast, and an ENQ or an ACK alone. It writes the status and frees
		 * the Skb when done.
		 */
		void		send(Skb *skb);

		inline const Stats *stats() const	{ return &m_stats; }

		/* Return the oldest burst the Engine logged into *b, from one reader on
		 * any core. Return false if there is none.
		 */
		bool		read_log(BurstLog *b);

		virtual void	poll();

	private:
		friend class Rx;

		enum Send {
			Send_Idle,
			Send_Wait,	/* for the line: the IDG, then the random wait */
			Send_Cts,	/* our RTS went: waiting for the CTS */
			Send_Data,	/* the data goes out */
			Send_Bcast,	/* our RTS to 255 went: the line must stay quiet */
			Send_Enq,	/* our ENQ or ACK went: waiting one IFG */
		};

		/* From Rx's interrupt, at each burst's end */
		void		burst_end(const Deframer::Result *r);
		void		answer_frame(uint8_t dst, uint8_t src, uint8_t type);
		void		arm();
		bool		deliver(unsigned int len);
		void		log(const Deframer::Result *r, unsigned int what);
		inline bool	answering(uint8_t node) const
		{
			return m_answer[node >> 5].load(std::memory_order_relaxed) >>
			       (node & 31) & 1;
		}

		/* From the poll */
		void		restart(Cable cable);
		void		go_active(unsigned int pair);
		void		go_idle();
		void		detect(uint64_t now);
		void		start_claim();
		void		claim_poll(uint64_t now);
		void		enq_done();
		void		send_poll(uint64_t now);
		bool		next_out(uint64_t now);
		void		wait_line(uint64_t now);
		void		collision();
		void		done(Skb::Status status);
		void		set_node(uint8_t node);
		void		drop_queue(Skb::Status status);

		Rx		m_rx;
		Tx		m_tx;
		SkbQueues	m_rxq;
		SkbQueue	m_sendq;
		Stats		m_stats;
		Tdl::SharedFifo<BurstLog, LOG> m_log;

		/* What the other cores see and ask */
		std::atomic<int>	m_pub_state;
		std::atomic<int>	m_pub_pair;
		std::atomic<uint8_t>	m_pub_node;
		std::atomic<uint32_t>	m_answer[8];
		std::atomic<bool>	m_control;
		std::atomic<int>	m_cable_req;	/* -1: none */
		std::atomic<uint32_t>	m_claim_req;	/* 0: none */

		/* The Engine's core: the poll and the interrupts */
		Cable		m_cable;
		volatile State	m_state;
		unsigned int	m_drive;	/* the pair the Engine drives, when Active */
		bool		m_pads;
		uint64_t	m_listen_since;
		volatile unsigned int m_detected;
		Skb *		m_cur;		/* the Skb the Deframer fills */
		uint8_t		m_answer_buf[3];
		volatile bool	m_heard;	/* a good frame since the poll last looked */

		/* Sending */
		volatile Send	m_send;
		Skb *		m_out;
		const uint8_t *	m_out_data;
		unsigned int	m_out_len;
		uint8_t		m_rts[3];
		bool		m_bcast;
		bool		m_enq;		/* an ENQ or ACK, sent alone */
		bool		m_idg;		/* the line stayed quiet for the IDG */
		uint64_t	m_until;
		uint64_t	m_from;
		volatile bool	m_other;	/* another frame came during our dialog */
		unsigned int	m_backoff, m_lcl_backoff;
		uint8_t		m_collsn_hist, m_defer_hist;
		unsigned int	m_defers, m_collisions;
		unsigned int	m_failed;	/* directed dialogs failed in a row */

		/* Claiming */
		uint8_t		m_lo, m_hi;	/* 0: no claim */
		uint8_t		m_node;
		uint8_t		m_hint;		/* the ID to try first */
		bool		m_claiming;
		uint8_t		m_cand;
		uint8_t		m_enq_buf[3];
		unsigned int	m_enqs;		/* left to send */
		uint64_t	m_next_enq;
		volatile bool	m_taken;	/* a frame to or from the candidate */
		volatile bool	m_dup;		/* another node uses ours */
	};

	/* Return the box's Engine, whether something started it or not (the simulator's
	 * app doesn't, for now)
	 */
	Engine *	engine();

} /* namespace Lt */

#endif /* __LT_ENGINE_H */
