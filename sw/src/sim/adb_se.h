#ifndef __ADB_SE_H
#define __ADB_SE_H

/*
 * The Mac SE's ADB (also the Plus and Classic's, and the Mac II's
 * design): a PIC1654S "ADB modem" (342S0440-B, 3.6864 MHz divided by 8:
 * one instruction is T = 2.170 us) does the bus; the ROM's ADB Manager
 * does the rest.
 *
 * Built from an analysis of both, from its figures in T. Not yet
 * counted instruction by instruction.
 *
 * AdbHostSe: the transceiver. The attention is 365 T (366 before a
 * Listen), bits are 16/31 T (a 1) and 30/16 T (a 0), the stop bit 31 T.
 * One SRQ sample 6 T after the stop bit's release, 26 samples 6 T apart
 * in all for its end (it carries on if it doesn't end). A reply's start
 * bit is looked for every 5 T, 26 times, from 16 T after the release (10
 * T after the SRQ's end). Bits follow the decoder's own sample schedule
 * (adb_se.cpp): roughly a 1 if the high outlasts the low; a low of 20
 * samples flags a timeout and makes a 0; a high outlasting the low by
 * about 28 T more ends the frame. Partial bytes are dropped, a 1-byte
 * reply counts as a timeout, and it stops after 8 bytes. Listen data
 * starts 74 T after the stop bit (95 T after an SRQ's end). The reset is
 * 1826 T low, and the modem restarts.
 *
 * SeController: the modem's autopoll, 3723 T after each transaction, only
 * when nothing else is going on: Talk R0 at the address of Mac OS's last
 * command of any kind, or at 3 if that address isn't in the table. The
 * ROM's SRQ policy: after an SRQ, Talk R0 to each device in table order
 * from the first. A reply with data ends it, unless an SRQ is pending (one
 * seen during the poll, that reply's included): then it starts over from
 * the first, as it does at the table's end. With no SRQ pending at the
 * end, autopoll goes on with the last one asked. There is no limit. SRQs
 * seen during a Listen or a Flush are lost. Transactions follow each
 * other with a gap standing for the 68k and the modem handshake. Not
 * modelled: after a report, the countdown restarts when the ROM idles
 * the modem (about 3739 T from there); every 84th slot has no autopoll.
 *
 * The ROM's address resolution is AdbManager's SE_ROM procedure.
 */

#include <cstdint>

#include "tdl_common.h"

#include "sim.h"
#include "adb_bus.h"
#include "adb_host.h"
#include "adb_controller.h"

class AdbHostSe : public AdbHost, private Sim::Timer::Client {
public:
	/* 3.6864 MHz / 8 */
	static const uint32_t CLOCK_HZ = 460800;

	AdbHostSe(AdbBus *bus, const char *name);

	virtual bool	busy() const	{ return m_state != IDLE; }
	virtual void	reset();
	virtual void	command(uint8_t cmd, const uint8_t *data, unsigned int len);

	uint64_t	now_cycle() const;
	Sim::time_ps_t	time_of(uint64_t c) const;

private:
	enum State {
		IDLE,
		TX,
		SRQ_SAMPLE,
		SRQ_WAIT,
		WINDOW,		/* the start bit's fall */
		BIT_LOW,	/* counting the low */
		BIT_HIGH,	/* counting the high */
		FINISHING,
	};

	enum After {
		AFTER_COMMAND,
		AFTER_DONE,
	};

	struct Edge {
		uint64_t	c;
		bool		low;
	};

	static const unsigned int MAX_EDGES = 2 * (2 + 8 + 1 + 1 + 64 + 1);

	virtual void	expired(Sim::Timer *timer);

	void		at(uint64_t c, State s);
	void		sample_at(uint64_t c, State s);
	void		add_edge(uint64_t c, bool low);
	uint64_t	add_bits(uint64_t c, uint8_t v, unsigned int bits);
	void		play(After after);
	void		after_rise(uint64_t c, bool srq);
	void		low_chain(uint64_t x, unsigned int a);
	void		bit(bool one, uint64_t x);
	void		finish();

	Sim::Scheduler *	m_sim;
	Sim::Timer	m_timer;
	State		m_state;
	After		m_after;

	uint8_t		m_cmd;
	bool		m_bus_reset;
	uint8_t		m_listen[8];
	unsigned int	m_listen_len;

	Edge		m_tx[MAX_EDGES];
	unsigned int	m_tx_count;
	unsigned int	m_tx_next;
	uint64_t	m_done_c;

	uint64_t	m_c;		/* the sample being taken */
	uint64_t	m_release;
	unsigned int	m_count;
	uint64_t	m_x;		/* the sample that saw the bit's fall */
	unsigned int	m_a;		/* the low chain's offset */
	unsigned int	m_low;		/* L: low samples, 2 T apart */
	unsigned int	m_high;		/* m: high samples */
	bool		m_start;	/* the start bit not decoded yet */
	uint8_t		m_acc;
	unsigned int	m_bits;
	uint8_t		m_data[8];
	unsigned int	m_len;
	bool		m_srq;
	bool		m_srq_long;	/* the SRQ wait ran out */
	bool		m_timeout;
	Result		m_result;
};

class SeController : public AdbController, private AdbHost::Client, private Sim::Timer::Client {
public:
	SeController(AdbBus *bus, const char *name);

	virtual bool	busy() const	{ return m_mac_pending || m_step == MAC; }
	virtual void	reset();
	virtual void	command(uint8_t cmd, const uint8_t *data, unsigned int len);
	virtual void	set_autopoll(bool on);
	virtual void	set_devices(const uint8_t *table, unsigned int count);
	virtual AdbHost *host()		{ return &m_host; }

private:
	enum Step {
		IDLE,
		MAC,		/* Mac OS's command */
		AUTOPOLL,	/* the modem's */
		SRQ_POLL,	/* the ROM's, after an SRQ */
	};

	virtual void	done(AdbHost *host, uint8_t cmd, const AdbHost::Result *r);
	virtual void	expired(Sim::Timer *timer);

	void		next(Sim::time_ps_t at);
	void		srq_start();
	void		target(unsigned int addr);

	AdbHostSe	m_host;
	Sim::Timer	m_timer;
	Step		m_step;

	bool		m_autopoll;	/* the ROM wants it (after init) */
	bool		m_saved;	/* the modem has a Talk to repeat */
	uint8_t		m_talk;		/* the Talk it repeats */
	uint16_t	m_devices;	/* in the table, one bit each */
	uint8_t		m_table[16];	/* the ROM's device table, in order */
	unsigned int	m_table_count;

	bool		m_polling;	/* the ROM's SRQ poll */
	unsigned int	m_poll_index;	/* the entry being asked */
	bool		m_srq_pending;	/* $15D.3 */

	bool		m_mac_pending;
	bool		m_mac_reset;
	uint8_t		m_mac_cmd;
	uint8_t		m_mac_data[8];
	unsigned int	m_mac_len;
};

#endif /* __ADB_SE_H */
