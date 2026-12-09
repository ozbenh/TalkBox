#ifndef __LT_BENCH_H
#define __LT_BENCH_H

/*
 * The LocalTalk tests' bench: the simulated chip with an Engine on a
 * poll loop, both pairs, and TalkBox's driver on each. The test thread
 * is core 0: run_to() runs the board in slices and, between them, does
 * what the Engine's core does (its poll), and what its client does: it
 * keeps the armed queue topped up, and collects the received packets and
 * the Engine's log.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "tdl_core.h"
#include "tdl_poll.h"
#include "sim.h"
#include "tdl_rp2040_sim.h"
#include "tdl_sim_board.h"
#include "tdl_gpio_sim.h"
#include "lt_pair.h"
#include "lt_driver.h"
#include "scc_rx.h"
#include "scc_tx.h"
#include "net/skb.h"
#include "net/localtalk/engine.h"
#include "net/localtalk/llap.h"
#include "net/localtalk/log.h"

typedef Tdl::Sim::Rp2040 SimChip;

#define LT_TXD_PIN	0
#define LT_RXA_PIN	3
#define LT_RXB_PIN	4

struct LtBench : public Sim::Timer::Client {
	static const unsigned int ARMED = 4;

	LtBench(SimChip::Model model, uint32_t hz = 0)
		: board(Sim::Scheduler::PACE_FAST), sim(*board.scheduler()),
		  chip(&board, model, hz),
		  a(LT_RXA_PIN), b(LT_RXB_PIN),
		  drv_a(&board, LT_TXD_PIN, LT_TXD_PIN + 1, &a),
		  drv_b(&board, LT_TXD_PIN, LT_TXD_PIN + 2, &b),
		  pool(32, 0), armed(0), own_rx(true), stop(&sim, this), stopped(false)
	{
		static const Lt::Engine::Pins pins = { LT_RXA_PIN, LT_RXB_PIN, LT_TXD_PIN };

		chip.seed_rand(5);
		engine.start(&loop, &pins);
	}

	virtual void expired(Sim::Timer *t) { stopped = true; }

	/* Run to t, in slices of slice */
	void run_to(Sim::time_ps_t t, Sim::time_ps_t slice = Sim::us(20))
	{
		while (sim.now() < t) {
			Sim::time_ps_t next = sim.now() + slice;
			stopped = false;
			stop.start(next < t ? next : t);
			while (!stopped)
				board.poll();
			loop.poll();
			client();
		}
	}

	inline void run_for(Sim::time_ps_t d)	{ run_to(sim.now() + d); }

	/* Run until done() or for at most d */
	template <class F> bool run_until(F done, Sim::time_ps_t d)
	{
		Sim::time_ps_t t = sim.now() + d;

		while (!done() && sim.now() < t)
			run_for(Sim::us(100));
		return done();
	}

	void client()
	{
		Lt::BurstLog l;
		Skb *skb;

		while (engine.read_log(&l)) {
			log.push_back(l);
			if (getenv("SHOW_LT"))
				Lt::print(&l, stdout);
		}
		if (!own_rx)
			return;
		while ((skb = engine.rx_queues()->received.pop())) {
			received.push_back(std::vector<uint8_t>(skb->data(),
								skb->data() + skb->len()));
			armed--;
			skb->free();
		}
		while (armed < ARMED && (skb = pool.alloc_rx())) {
			engine.rx_queues()->armed.push(skb);
			armed++;
		}
	}

	/* Have the Engine send packet; return the Skb, which comes back to the pool */
	Skb *send(const std::vector<uint8_t> &p)
	{
		Skb *skb = pool.alloc();

		skb->reset(16);
		memcpy(skb->put(p.size()), p.data(), p.size());
		engine.send(skb);
		return skb;
	}

	/* The bursts with a frame in them, from the log */
	std::vector<Lt::BurstLog> framed() const
	{
		std::vector<Lt::BurstLog> out;
		for (const Lt::BurstLog &l : log)
			if (l.len || l.aborted)
				out.push_back(l);
		return out;
	}

	Sim::Board	board;
	Sim::Scheduler &sim;
	SimChip		chip;
	LtPair		a, b;
	LtDriver	drv_a, drv_b;
	Tdl::PollLoop	loop;
	Lt::Engine	engine;
	SkbPool		pool;
	unsigned int	armed;
	bool		own_rx;		/* false: another client has the received queue */
	Sim::Timer	stop;
	bool		stopped;
	std::vector<Lt::BurstLog> log;
	std::vector<std::vector<uint8_t>> received;
};

/* A packet: header, and for a data packet data_len bytes from the DDP length on */
static inline std::vector<uint8_t> lt_packet(unsigned int dst, unsigned int src, unsigned int type,
					     unsigned int data_len = 0, unsigned int seed = 1)
{
	std::vector<uint8_t> p = { (uint8_t)dst, (uint8_t)src, (uint8_t)type };
	if (data_len) {
		p.push_back((data_len >> 8) & 3);
		p.push_back(data_len & 0xff);
		srand(seed);
		for (unsigned int i = 2; i < data_len; i++)
			p.push_back(rand() & 0xff);
	}
	return p;
}

#endif /* __LT_BENCH_H */
