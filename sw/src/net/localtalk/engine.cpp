/*
 * The LocalTalk Engine (engine.h)
 *
 * The receive interrupt (burst_end()) does what can't wait: it answers RTS and ENQ, and
 * sends the data of our own dialog when its CTS comes. The poll does the rest: it looks
 * for the pair, waits for the line before each dialog, gives up on answers that don't
 * come, and claims the node ID. Inside AppleTalk's appendix B is the model.
 *
 * The poll masks the interrupts each time it touches what the interrupt touches too: the
 * sender, the armed queue, the Skb the Deframer fills.
 */
#include <cstring>

#include "tdl_core.h"
#include "tdl_timer.h"

#include "engine.h"
#include "llap.h"

/* Idle: how long Rx listens to each pair, in us */
#define DWELL_US		300000
/* Claiming: how many ENQs, how far apart, in us */
#define CLAIM_ENQS		20
#define ENQ_SPACING_US		50000
/* Back to Idle after that many directed dialogs failed in a row */
#define FAILED_DIALOGS		5

using namespace Tdl;

namespace Lt {

	static Engine s_engine;

	Engine *engine()
	{
		return &s_engine;
	}

	Engine::Engine()
		: m_rx(), m_tx(), m_rxq(), m_sendq(), m_stats(), m_log(), m_pub_state(State_Idle),
		  m_pub_pair(-1), m_pub_node(0), m_answer(), m_control(false), m_cable_req(-1),
		  m_claim_req(0), m_cable(Cable_Auto), m_state(State_Idle), m_drive(0),
		  m_pads(false), m_listen_since(0), m_detected(0), m_cur(nullptr), m_answer_buf(),
		  m_heard(false), m_send(Send_Idle), m_out(nullptr), m_out_data(nullptr),
		  m_out_len(0), m_rts(), m_bcast(false), m_enq(false), m_idg(false), m_until(0),
		  m_from(0), m_other(false), m_backoff(0), m_lcl_backoff(0), m_collsn_hist(0),
		  m_defer_hist(0), m_defers(0), m_collisions(0), m_failed(0), m_lo(0), m_hi(0),
		  m_node(0), m_hint(0), m_claiming(false), m_cand(0), m_enq_buf(), m_enqs(0),
		  m_next_enq(0),
		  m_taken(false), m_dup(false)
	{
	}

	void Engine::start(PollLoop *loop, const Pins *pins)
	{
		m_rx.start(this, pins->rxa, pins->rxb, Rx::Pair_A);
		m_tx.start(pins->txd);
		m_listen_since = timer_now_us();
		attach(loop);
	}

	/* The requests from any core: the poll picks them up */

	void Engine::set_cable(Cable cable)
	{
		m_cable_req.store(cable);
	}

	void Engine::claim(uint8_t lo, uint8_t hi, uint8_t hint)
	{
		m_claim_req.store(1u << 24 | (uint32_t)lo << 16 | (uint32_t)hi << 8 | hint);
	}

	void Engine::answer(uint8_t node, bool on)
	{
		uint32_t bit = 1u << (node & 31);

		if (on)
			m_answer[node >> 5].fetch_or(bit);
		else
			m_answer[node >> 5].fetch_and(~bit);
	}

	void Engine::deliver_control(bool on)
	{
		m_control.store(on);
	}

	void Engine::send(Skb *skb)
	{
		m_sendq.push(skb);
	}

	bool Engine::read_log(BurstLog *b)
	{
		const BurstLog *p = m_log.peek();

		if (!p)
			return false;
		*b = *p;
		m_log.pop();
		return true;
	}

	/*
	 * The receive interrupt
	 */

	void TDL_RAM_FUNC(Engine::log)(const Deframer::Result *r, unsigned int what)
	{
		BurstLog b;

		b.start = m_rx.last_start();
		b.length = (uint32_t)(m_rx.last_end() - b.start);
		b.pair = m_rx.pair();
		memcpy(b.hdr, r->hdr, sizeof(b.hdr));
		b.len = r->len;
		b.frames = r->frames;
		b.good = r->good;
		b.aborted = r->aborted;
		b.what = what;
		if (!m_log.try_push(b))
			m_stats.log_lost++;
	}

	/* Give the Deframer an Skb from the armed queue for the next burst, if there is one */
	void TDL_RAM_FUNC(Engine::arm)()
	{
		if (!m_cur) {
			m_cur = m_rxq.armed.pop();
			if (m_cur)
				m_cur->reset(RX_OFFSET);
		}
		if (m_cur)
			m_rx.deframer()->set_buffer(m_cur->data(), PACKET_MAX + 2);
		else
			m_rx.deframer()->set_buffer(nullptr, 0);
	}

	/* Push the burst's frame on the received queue, if the Deframer wrote it into an
	 * Skb, and arm the next one
	 */
	bool TDL_RAM_FUNC(Engine::deliver)(unsigned int len)
	{
		if (!m_cur || m_rx.deframer()->buffer() != m_cur->data()) {
			m_stats.no_skb++;
			arm();
			return false;
		}
		m_cur->put(len);
		m_rxq.received.push(m_cur);
		m_cur = nullptr;
		m_stats.received++;
		arm();
		return true;
	}

	void TDL_RAM_FUNC(Engine::answer_frame)(uint8_t dst, uint8_t src, uint8_t type)
	{
		m_answer_buf[HDR_DST] = dst;
		m_answer_buf[HDR_SRC] = src;
		m_answer_buf[HDR_TYPE] = type;
		m_tx.send(m_drive, m_answer_buf, sizeof(m_answer_buf), Lead_Answer);
	}

	void TDL_RAM_FUNC(Engine::burst_end)(const Deframer::Result *r)
	{
		m_stats.bursts++;
		if (m_state == State_Idle) {
			if (r->frames)
				m_detected = m_detected + r->frames;
			log(r, r->frames ? What_Detect : What_None);
			return;
		}
		if (!m_cur)
			arm();
		if (!r->good) {
			if (r->len || r->aborted)
				m_stats.bad++;
			log(r, r->len || r->aborted ? What_Bad : What_None);
			return;
		}

		uint8_t dst = r->hdr[HDR_DST], src = r->hdr[HDR_SRC], type = r->hdr[HDR_TYPE];
		unsigned int len = r->len - 2;
		bool control = type & LLAP_CONTROL;

		if (control ? len != 3 : len < 5 || len > PACKET_MAX) {
			m_stats.bad++;
			log(r, What_Bad);
			return;
		}
		m_stats.frames++;
		m_heard = true;

		/* Our own dialog: its CTS, or a collision */
		if (m_send == Send_Cts) {
			if (type == Llap_Cts && dst == m_rts[HDR_SRC] && src == m_rts[HDR_DST] &&
			    !m_tx.busy()) {
				m_tx.send(m_drive, m_out_data, m_out_len, Lead_Answer);
				m_send = Send_Data;
				log(r, What_Data);
				return;
			}
			m_other = true;
		} else if (m_send == Send_Bcast || m_send == Send_Enq) {
			m_other = true;
		}
		if (m_claiming && (dst == m_cand || src == m_cand))
			m_taken = true;
		if (m_node && src == m_node && type != Llap_Enq)
			m_dup = true;

		unsigned int what = What_None;

		switch (type) {
		case Llap_Rts:
			if (dst == NODE_BROADCAST || !answering(dst))
				break;
			if (!m_cur) {
				m_stats.no_skb++;
				what = What_NoSkb;
			} else if (m_tx.busy()) {
				what = What_Busy;
			} else {
				answer_frame(src, dst, Llap_Cts);
				what = What_Cts;
			}
			break;
		case Llap_Enq:
			if (answering(dst)) {
				if (m_tx.busy()) {
					what = What_Busy;
				} else {
					answer_frame(dst, dst, Llap_Ack);
					what = What_Ack;
				}
			}
			if (m_control.load(std::memory_order_relaxed) && what != What_Ack &&
			    deliver(len))
				what = What_Received;
			break;
		case Llap_Ack:
			if (m_control.load(std::memory_order_relaxed) && deliver(len))
				what = What_Received;
			break;
		case Llap_Cts:
			break;
		default:
			if (control)
				break;
			if (dst != NODE_BROADCAST && !answering(dst))
				break;
			what = deliver(len) ? What_Received : What_NoSkb;
			break;
		}
		log(r, what);
	}

	/*
	 * The poll
	 */

	void Engine::poll()
	{
		uint64_t now = timer_now_us();
		int cable = m_cable_req.exchange(-1);

		if (cable >= 0)
			restart((Cable)cable);

		uint32_t claim = m_claim_req.exchange(0);

		if (claim) {
			m_lo = claim >> 16;
			m_hi = claim >> 8;
			m_hint = claim;
			if (m_lo < 1 || m_hi > 254 || m_lo > m_hi)
				m_lo = m_hi = 0;
			if (m_state == State_Active)
				start_claim();
		}

		if (m_state == State_Idle) {
			drop_queue(Skb::Status_NoRoute);
			detect(now);
			return;
		}

		/* Give the Deframer an Skb, if the client armed one since */
		if (!m_cur) {
			Core::irq_state_t s = Core::mask();

			arm();
			Core::unmask(s);
		}

		/* Someone took our node ID: claim another */
		if (m_dup) {
			m_dup = false;
			if (m_node && !m_claiming) {
				m_hint = 0;
				start_claim();
			}
		}
		claim_poll(now);
		send_poll(now);

		if (m_heard) {
			m_heard = false;
			m_failed = 0;
		}
		if (m_failed >= FAILED_DIALOGS && m_cable == Cable_Auto)
			go_idle();
	}

	/* Free every Skb waiting to go out with status */
	void Engine::drop_queue(Skb::Status status)
	{
		Skb *skb;

		while ((skb = m_sendq.pop())) {
			skb->status = status;
			m_stats.no_route++;
			skb->free();
		}
	}

	void Engine::set_node(uint8_t node)
	{
		if (m_node)
			answer(m_node, false);
		m_node = node;
		if (node)
			answer(node, true);
		m_pub_node.store(node);
	}

	/* Stop what goes on, and start again with the new cable setting */
	void Engine::restart(Cable cable)
	{
		m_cable = cable;
		if (m_state == State_Active)
			go_idle();
		drop_queue(Skb::Status_Reset);
		if (cable == Cable_Straight)
			go_active(Rx::Pair_A);
		else if (cable == Cable_Crossed)
			go_active(Rx::Pair_B);
	}

	/* The Mac sends on pair: listen to it, drive the other one, and claim the node ID */
	void Engine::go_active(unsigned int pair)
	{
		Core::irq_state_t s = Core::mask();

		if (m_rx.pair() != pair)
			m_rx.set_pair(pair);
		m_drive = pair ^ 1;
		m_state = State_Active;
		m_send = Send_Idle;
		arm();
		Core::unmask(s);

		m_tx.give_pads(m_drive);
		m_pads = true;
		m_failed = 0;
		m_heard = false;
		m_pub_pair.store(pair);
		m_pub_state.store(State_Active);
		if (m_lo)
			start_claim();
	}

	/* Back to looking for the Mac's pair: give up on what goes out, and the node ID */
	void Engine::go_idle()
	{
		Core::irq_state_t s = Core::mask();

		m_state = State_Idle;
		m_rx.deframer()->set_buffer(nullptr, 0);
		Core::unmask(s);

		while (m_tx.busy())
			;
		if (m_out)
			done(Skb::Status_Reset);
		m_send = Send_Idle;
		if (m_pads) {
			m_tx.take_pads(m_drive);
			m_pads = false;
		}
		m_claiming = false;
		/* The hint for the next claim */
		if (m_node)
			m_hint = m_node;
		set_node(0);
		m_detected = 0;
		m_listen_since = timer_now_us();
		m_pub_pair.store(-1);
		m_pub_state.store(State_Idle);
	}

	/* Idle: the first good frame picks its pair; otherwise try the other pair, while the
	 * line is quiet
	 */
	void Engine::detect(uint64_t now)
	{
		if (m_cable != Cable_Auto)
			return;
		if (m_detected) {
			go_active(m_rx.pair());
			return;
		}
		if (now - m_listen_since < DWELL_US)
			return;

		Core::irq_state_t s = Core::mask();

		if (!m_rx.active() && !m_detected) {
			m_rx.set_pair(m_rx.pair() ^ 1);
			m_listen_since = now;
		}
		Core::unmask(s);
	}

	/*
	 * Claiming the node ID: ENQs for a candidate, CLAIM_ENQS of them ENQ_SPACING_US
	 * apart. Any frame to or from the candidate means another node has it: try another.
	 */

	static uint8_t random_in(uint8_t lo, uint8_t hi, uint8_t not_this)
	{
		unsigned int n = hi - lo + 1;
		uint8_t id;

		do
			id = lo + rand32() % n;
		while (id == not_this && n > 1);
		return id;
	}

	/* Claim a node ID, m_hint first if it is in the range */
	void Engine::start_claim()
	{
		if (!m_lo)
			return;
		set_node(0);
		m_cand = m_hint >= m_lo && m_hint <= m_hi ? m_hint : random_in(m_lo, m_hi, 0);
		m_enqs = CLAIM_ENQS;
		m_taken = false;
		m_claiming = true;
		m_next_enq = timer_now_us();
	}

	void Engine::claim_poll(uint64_t now)
	{
		if (!m_claiming || !m_taken || m_send == Send_Enq)
			return;
		m_taken = false;
		m_cand = random_in(m_lo, m_hi, m_cand);
		m_enqs = CLAIM_ENQS;
	}

	/* An ENQ went, and its wait is over */
	void Engine::enq_done()
	{
		m_next_enq = timer_now_us() + ENQ_SPACING_US;
		if (m_taken) {
			m_taken = false;
			m_cand = random_in(m_lo, m_hi, m_cand);
			m_enqs = CLAIM_ENQS;
			return;
		}
		if (--m_enqs)
			return;
		m_claiming = false;
		set_node(m_cand);
	}

	/*
	 * Sending
	 */

	/* Pick what goes out next: an ENQ when one is due, else a packet from the queue */
	bool Engine::next_out(uint64_t now)
	{
		if (m_claiming) {
			if (now < m_next_enq)
				return false;
			m_enq_buf[HDR_DST] = m_cand;
			m_enq_buf[HDR_SRC] = m_cand;
			m_enq_buf[HDR_TYPE] = Llap_Enq;
			m_out = nullptr;
			m_out_data = m_enq_buf;
			m_out_len = sizeof(m_enq_buf);
			m_enq = true;
			m_bcast = false;
		} else {
			Skb *skb = m_sendq.pop();

			if (!skb)
				return false;
			uint8_t type = skb->len() >= 3 ? skb->data()[HDR_TYPE] : 0;
			bool alone = type == Llap_Enq || type == Llap_Ack;

			/* An ENQ or an ACK goes out alone, without an RTS; the client never
			 * sends an RTS or a CTS, which belong to the Engine's dialogs
			 */
			if (skb->len() < 3 || skb->len() > PACKET_MAX ||
			    (type & LLAP_CONTROL && (!alone || skb->len() != 3))) {
				skb->status = Skb::Status_NoRoute;
				m_stats.no_route++;
				skb->free();
				return false;
			}
			m_out = skb;
			m_out_data = skb->data();
			m_out_len = skb->len();
			m_enq = alone;
			m_bcast = m_out_data[HDR_DST] == NODE_BROADCAST;
			m_rts[HDR_DST] = m_out_data[HDR_DST];
			m_rts[HDR_SRC] = m_out_data[HDR_SRC];
			m_rts[HDR_TYPE] = Llap_Rts;
		}

		/* The backoff, from the recent history (appendix B) */
		if (__builtin_popcount(m_collsn_hist) > 2) {
			m_backoff = m_backoff * 2 > 2 ? m_backoff * 2 : 2;
			if (m_backoff > 16)
				m_backoff = 16;
			m_collsn_hist = 0;
		} else if (__builtin_popcount(m_defer_hist) < 2) {
			m_backoff /= 2;
			m_defer_hist = 0xff;
		}
		m_collsn_hist <<= 1;
		m_defer_hist <<= 1;
		m_defers = 0;
		m_collisions = 0;
		m_lcl_backoff = m_backoff;
		m_idg = false;
		m_send = Send_Wait;
		return true;
	}

	/* Wait for the line: quiet for the IDG, then for the random wait, then send the
	 * dialog's first frame. Activity during the random wait is a deferral.
	 */
	void Engine::wait_line(uint64_t now)
	{
		if (m_rx.active() || m_tx.busy()) {
			if (m_lcl_backoff < 2)
				m_lcl_backoff = 2;
			m_defer_hist |= 1;
			m_idg = false;
			return;
		}
		if (!m_idg) {
			uint64_t quiet = m_rx.last_end();

			if (m_tx.off_at() > quiet)
				quiet = m_tx.off_at();
			if (now - quiet < IDG_US)
				return;
			m_idg = true;
			m_from = now;
			m_until = now + (m_lcl_backoff ? rand32() % m_lcl_backoff : 0) * SLOT_US;
		}

		bool deferred = m_rx.last_start() >= m_from;

		if (!deferred && now < m_until)
			return;

		Core::irq_state_t s = Core::mask();

		deferred = deferred || m_rx.active() || m_rx.last_start() >= m_from;
		if (!deferred) {
			m_other = false;
			m_tx.send(m_drive, m_enq ? m_out_data : m_rts, 3, Lead_Sync);
			m_send = m_enq ? Send_Enq : m_bcast ? Send_Bcast : Send_Cts;
			m_from = timer_now_us();
		}
		Core::unmask(s);
		if (!deferred)
			return;

		m_idg = false;
		if (m_lcl_backoff < 2)
			m_lcl_backoff = 2;
		m_defer_hist |= 1;
		m_stats.deferrals++;
		if (++m_defers > MAX_DEFERS)
			done(Skb::Status_Deferrals);
	}

	/* Our dialog failed: wait for the line again, with a longer backoff */
	void Engine::collision()
	{
		m_stats.collisions++;
		m_collsn_hist |= 1;
		if (++m_collisions > MAX_COLLISIONS) {
			if (!m_bcast) {
				m_failed++;
				m_stats.failed++;
			}
			done(Skb::Status_Collisions);
			return;
		}
		m_lcl_backoff = m_lcl_backoff * 2 > 2 ? m_lcl_backoff * 2 : 2;
		if (m_lcl_backoff > 16)
			m_lcl_backoff = 16;
		m_idg = false;
		m_send = Send_Wait;
	}

	void Engine::done(Skb::Status status)
	{
		if (m_out) {
			if (status == Skb::Status_Sent) {
				m_stats.sent++;
				/* Only a CTS shows that the Mac is there */
				if (!m_bcast && !m_enq)
					m_failed = 0;
			}
			m_out->status = status;
			m_out->free();
			m_out = nullptr;
		}
		m_send = Send_Idle;
	}

	void Engine::send_poll(uint64_t now)
	{
		Core::irq_state_t s;

		switch (m_send) {
		case Send_Idle:
			if (!next_out(now))
				return;
			/* Fall through */
		case Send_Wait:
			wait_line(now);
			return;
		case Send_Cts:
			/* The dialog failed if the line is quiet one IFG after our RTS, or if a
			 * frame came that wasn't the CTS. A CTS under way is still active then.
			 */
			if (m_tx.busy() || m_rx.active())
				return;
			if (!m_other && now < m_tx.off_at() + IFG_US)
				return;
			s = Core::mask();
			if (m_send == Send_Cts)
				collision();
			Core::unmask(s);
			return;
		case Send_Data:
			if (!m_tx.busy())
				done(Skb::Status_Sent);
			return;
		case Send_Bcast:
			/* The line must stay quiet one IFG after our RTS to 255 */
			if (m_tx.busy())
				return;
			if (m_other || m_rx.active() || m_rx.last_start() >= m_from) {
				collision();
				return;
			}
			if (now < m_tx.off_at() + IFG_US)
				return;
			s = Core::mask();
			if (!m_rx.active() && m_rx.last_start() < m_from) {
				m_tx.send(m_drive, m_out_data, m_out_len, Lead_Answer);
				m_send = Send_Data;
			}
			Core::unmask(s);
			if (m_send != Send_Data)
				collision();
			return;
		case Send_Enq:
			/* An ACK under way is still active one IFG after our ENQ */
			if (m_tx.busy() || m_rx.active() || now < m_tx.off_at() + IFG_US)
				return;
			/* The client's ENQ or ACK is fire and forget too: the ACK to an ENQ
			 * comes back through deliver_control()
			 */
			if (m_out) {
				done(Skb::Status_Sent);
				return;
			}
			m_send = Send_Idle;
			enq_done();
			return;
		}
	}

} /* namespace Lt */
