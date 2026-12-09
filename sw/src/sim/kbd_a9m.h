#ifndef __KBD_A9M_H
#define __KBD_A9M_H

/*
 * Behavioural model of Apple's ADB keyboards with an 8049: the Apple
 * Extended Keyboard II (A9M3501) and the Apple Keyboard (A9M0115).
 *
 * Built from an analysis of the A9M3501's firmware and an annotated
 * disassembly of its bus code.
 * Not an emulation of the 8049: the model follows the firmware's polling
 * loops, at the instants its instructions give, in machine cycles of
 * 2.5 us (15 clocks of the 6 MHz crystal). A JT1 or JNT1 samples the
 * line at its start; an ORL or ANL P1 changes the pin at its end.
 * Its quirks come from there: attentions seen from two low polls,
 * spurious attentions, missed commands during long passes, deaf times,
 * a bit decided by comparing its high and low halves on 5 us samples.
 *
 * Each keyboard has its own crystal error and power-on instant, which
 * is all that makes two of them differ in timing. For tests, a large
 * crystal error stretches all its timing, and tlt_extra delays its
 * replies: variants that are not Apple's.
 *
 * The bus side follows the firmware to the cycle (checked edge for edge
 * against a cycle-level simulation of the ROMs). The keys are simplified
 * on purpose: the keyboards are there to exercise the bus. What the
 * firmware really does (from a review of the ROM), not modelled:
 * - the key matrix (ROM $380 + row * 8 + bit; modifiers on P2 through
 *   $370 or $378 by handler; right Option on T0): here modifiers are seen
 *   in the modifier pass, other keys in row (code & 15);
 * - pass lengths with key events depend on where keys sit in the list
 *   of held keys: here averaged;
 * - Power goes alone as $7F $7F / $FF $FF; handler 2 merges Shift,
 *   Control and the two Options, and queues a merged up twice; ghosting
 *   holds keys back; the 3501's reset keeps the right Option latch.
 * Modelled from the review: downs are reported by the FIFO pass if
 * still down, ups and modifiers by their own pass; the FIFO takes 32
 * events between two drains, changes waiting while it is full; Talk R2
 * reads the keys live.
 */

#include <cstdint>

#include "tdl_common.h"

#include "sim.h"
#include "adb_bus.h"

class KbdA9M : public AdbBus::Port, private Sim::Timer::Client {
public:
	enum Model {
		A9M3501,	/* Apple Extended Keyboard II */
		A9M0115,	/* Apple Keyboard */
	};

	struct Config {
		Model		model;
		/* The crystal's error, in parts per million */
		int		ppm;
		/* Power-on, from simulated time 0 */
		Sim::time_ps_t	power_on;
		/* The 3501's INT pin low: handler 5 (ISO) rather than 2 */
		bool		int_low;
		/* Not Apple's: machine cycles added to every reply's Tlt, to
		 * test against devices slower to answer (0: the firmware's)
		 */
		unsigned int	tlt_extra;
	};

	KbdA9M(AdbBus *bus, const char *name, const Config *config);

	/* A key goes down or up (ADB key code, 0 to $7F). It is seen when
	 * its row is next scanned.
	 */
	void		key(unsigned int code, bool down);

	/* What the Mac sees of it */
	inline unsigned int address() const	{ return m_addr; }
	inline unsigned int handler() const	{ return m_handler; }
	inline bool	srq_enabled() const	{ return m_srq_enable; }
	inline bool	collided() const	{ return m_collision; }
	/* Listen R2's LED bits (byte 2, bits 2-0; 0 = on) */
	inline unsigned int leds() const	{ return m_leds; }
	/* 3501: a command has come for its address since the last reset */
	inline bool	addressed() const	{ return m_addressed; }

	/* Counts, for tests */
	struct Stats {
		unsigned int	attentions;	/* attention handler entered */
		unsigned int	resets;		/* bus resets and SendResets */
		unsigned int	commands;	/* commands received whole */
		unsigned int	srqs;		/* service requests sent */
		unsigned int	replies;	/* packets sent whole */
		unsigned int	collisions;	/* packets abandoned */
		unsigned int	aborts;		/* receptions abandoned */
		unsigned int	dropped;	/* key events lost, FIFO full */
	};
	inline const Stats *stats() const	{ return &m_stats; }

private:
	static const unsigned int FIFO_SIZE = 32;
	static const unsigned int MAX_TX_EVENTS = 8 * (2 + 64);

	/* Where the firmware is: what the next timer means */
	enum State {
		ST_OFF,		/* before power-on */
		ST_POLL,	/* main loop: poll the line */
		ST_ATT,		/* attention: wait for the line to rise */
		ST_RX_LOW,	/* receiver: low chain */
		ST_RX_HIGH,	/* receiver: high chain */
		ST_STOP_RISE,	/* matched command: wait for its stop bit to rise */
		ST_SRQ_START,
		ST_SRQ_END,
		ST_DISPATCH,	/* stop bit rose: act on the command */
		ST_LISTEN,	/* wait for the start bit of Listen data */
		ST_TX,		/* sending a packet */
		ST_RESET,	/* the attention became a reset */
	};

	/* What a reception is for */
	enum RxFor {
		RX_COMMAND,	/* the sync, then the 8 command bits */
		RX_LISTEN,	/* the start bit, then 16 data bits */
	};

	enum TxAction {
		TX_PULL,
		TX_RELEASE,
		TX_CHECK_LOW,	/* abandon if the line is low */
		TX_CHECK_FALL,	/* abandon if it fell after 'since' */
		TX_PRESTART,	/* as CHECK_FALL, before driving at all */
		TX_DONE,
	};

	struct TxEvent {
		Sim::time_ps_t	at;
		TxAction	action;
		Sim::time_ps_t	since;
	};

	virtual void	expired(Sim::Timer *timer);
	virtual void	edge(Sim::time_ps_t t, bool level);

	inline Sim::time_ps_t cyc(int64_t n) const	{ return (Sim::time_ps_t)(n * (int64_t)m_cyc_ps); }
	inline Sim::time_ps_t now() const	{ return m_sim->now(); }
	inline bool	line() const		{ return bus()->level(); }
	/* A falling edge after t ? (the T counter, cleared at t) */
	inline bool	fell_since(Sim::time_ps_t t) const { return m_last_fall > t; }
	void		at(Sim::time_ps_t t, State s);

	void		power_on();
	void		reset(bool full);
	void		reinit_keys();
	void		poll_at(Sim::time_ps_t t);
	void		poll();
	Sim::time_ps_t	pass_length(bool first_low);
	void		attention_check();

	void		rx_start_sync(Sim::time_ps_t first_check);
	void		rx_bit_fall();
	void		rx_low();
	void		rx_high();
	Sim::time_ps_t	rx_high_at(unsigned int i) const;
	void		rx_abort(Sim::time_ps_t poll);
	void		rx_done();
	void		command(uint8_t cmd);
	void		stop_rise();
	void		dispatch();
	void		listen_wait();
	void		listen_done();

	void		transmit(const uint8_t *data, unsigned int len, unsigned int start_cycles,
				 unsigned int end_cycles);
	void		tx_event();
	void		tx_end(bool whole);
	void		talk_r0();

	Sim::Scheduler *	m_sim;
	Config		m_config;
	uint64_t	m_cyc_ps;
	Sim::Timer	m_timer;
	State		m_state;

	/* The firmware's state */
	unsigned int	m_addr;
	unsigned int	m_handler;
	bool		m_srq_enable;
	bool		m_addressed;	/* 3501: scanning */
	bool		m_pending;	/* key events queued */
	bool		m_collision;
	uint8_t		m_seed;		/* Talk R3's random nibble */
	unsigned int	m_leds;
	bool		m_f0;		/* SRQ wanted, decided after the attention */
	bool		m_f1;		/* main loop: line seen high */

	/* The line, as the T counter sees it */
	Sim::time_ps_t	m_last_fall;
	Sim::time_ps_t	m_t_clear;

	/* Main loop */
	unsigned int	m_scan;		/* next pass: 0 modifiers, 1-16 rows 15-0, 17 FIFO */
	Sim::time_ps_t	m_pass_end;
	unsigned int	m_queue_pending; /* events found this pass, queued at its end */
	uint8_t		m_queue[16];

	/* Keys: as pressed, and as the firmware last saw them */
	bool		m_down[128];
	bool		m_image[128];
	uint8_t		m_fifo[FIFO_SIZE];
	unsigned int	m_fifo_head;
	unsigned int	m_fifo_count;
	unsigned int	m_fifo_used;	/* events written since it was drained */
	/* Downs seen by the row passes, for the FIFO pass */
	uint32_t	m_downs_pending[4];
	unsigned int	m_downs;

	/* Attention */
	Sim::time_ps_t	m_att_entry;
	unsigned int	m_att_checks;

	/* Receiver */
	RxFor		m_rx_for;
	unsigned int	m_rx_bits;	/* still to receive */
	unsigned int	m_rx_count;	/* received */
	uint32_t	m_rx_value;
	Sim::time_ps_t	m_rx_fall;	/* when the last fall was sampled */
	unsigned int	m_rx_k;		/* low chain check */
	bool		m_rx_byte2;	/* the low chain of $673: a byte's first bit */
	unsigned int	m_rx_i;		/* high chain check */
	unsigned int	m_rx_e;		/* where the high chain was entered */
	Sim::time_ps_t	m_rx_e_at;	/* and when */

	/* Command */
	uint8_t		m_cmd;
	Sim::time_ps_t	m_stop_fall;
	Sim::time_ps_t	m_rise;		/* the stop bit's rise, as sampled */
	unsigned int	m_checks;
	Sim::time_ps_t	m_check_at;	/* the first of a series of checks */

	/* Transmitter */
	TxEvent		m_tx[MAX_TX_EVENTS];
	unsigned int	m_tx_count;
	unsigned int	m_tx_next;
	unsigned int	m_tx_keys;	/* Talk R0: FIFO entries sent */
	unsigned int	m_tx_end;	/* from the stop bit's release to the poll */

	Stats		m_stats;
};

#endif /* __KBD_A9M_H */
