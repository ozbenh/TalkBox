#ifndef __ADB_EGRET_H
#define __ADB_EGRET_H

/*
 * Egret (341S0850, a 68HC05 at 2.097152 MHz): the ADB controller of the
 * Mac LC, IIsi and other Macs of its time.
 *
 * Built from an analysis of its ROM and an annotated disassembly. Times are
 * in Egret cycles (0.4768 us), counted from its instructions (addresses in
 * comments). A BSET or BCLR changes the pin at its end. A BRSET or BRCLR
 * is taken to read the port in its third cycle, which the disassembly
 * doesn't settle.
 *
 * AdbHostEgret: the bit-banging transceiver. No collision detection, no
 * check that the bus is idle. The SRQ is one sample, 8 cycles after the
 * stop bit's release. A reply is received by polling the line every 11
 * cycles, counting up while it is low and down while it is high: the
 * sign makes the bit. The frame ends on a long high or a low under about
 * 17 us; partial bytes are dropped; after 8 bytes it returns at once. Talk
 * R3 replies have bit 4 of their first byte cleared.
 *
 * EgretController: the firmware's main loop. Autopoll is a countdown of
 * (rate - 2) passes of 0.933 ms, then a Talk R0 to the current address
 * $B3. After an SRQ, Egret searches by itself: the previous address $B4,
 * then the listed addresses going down, the current one again, then the
 * unlisted ones, with a gap before each Talk. Mac OS's commands are taken
 * between passes; a Talk to a listed address makes it current; only a
 * Talk restarts the countdown. Talk R0 replies from address 2 are sniffed
 * for Command+Power (NMI: the reply is dropped, if enabled) and
 * Control+Command+Power.
 * Not modelled: the power-key Talk R2 polls, and the boot sequence.
 *
 * Option v100: the 344S0100 firmware, where any command moves the target
 * and restarts the countdown.
 */

#include <cstdint>

#include "tdl_common.h"

#include "sim.h"
#include "adb_bus.h"
#include "adb_host.h"
#include "adb_controller.h"

class AdbHostEgret : public AdbHost, private Sim::Timer::Client {
public:
	static const uint32_t CLOCK_HZ = 2097152;

	/* Flags of the last transaction ($95) */
	enum {
		F_SRQ		= 0x01,
		F_TIMEOUT	= 0x02,	/* no reply */
		F_SRQ_LONG	= 0x04,	/* with F_TIMEOUT */
		F_LOW		= 0x08,	/* the line held low */
	};

	/* v100: the 344S0100 firmware */
	AdbHostEgret(AdbBus *bus, const char *name, bool v100 = false);

	virtual bool	busy() const	{ return m_state != IDLE; }
	/* SendReset ($13DE): 3.01 ms low */
	virtual void	reset();
	/* SendCmd ($1C71), entered now */
	virtual void	command(uint8_t cmd, const uint8_t *data, unsigned int len);

	inline uint8_t	flags() const	{ return m_flags; }

	/* Egret's clock: the first cycle at or after now; when cycle c is */
	uint64_t	now_cycle() const;
	Sim::time_ps_t	time_of(uint64_t c) const;

private:
	enum State {
		IDLE,
		TX,		/* playing edges */
		SRQ_SAMPLE,	/* $1CB8 */
		SRQ_WAIT,	/* $1CBF */
		WINDOW,		/* $1CE4: the start bit's fall */
		START_LOW,	/* $1CF1: its rise */
		START_HIGH,	/* $1CFE: the first data bit's fall */
		BIT_LOW,	/* $1D0A: counting up */
		BIT_HIGH,	/* $1D15: counting down */
		BIT_HIGH2,	/* $1D1B */
		BIT_TAIL,	/* $1D22: up to 16 more */
		NEXT,		/* $1D47: a fall already? */
		FINISHING,	/* the routine returns */
	};

	enum After {
		AFTER_COMMAND,	/* the stop bit: SRQ, then Talk or Listen */
		AFTER_DONE,
	};

	struct Edge {
		uint64_t	c;
		bool		low;
	};

	static const unsigned int MAX_EDGES = 2 * (3 + 1 + 64 + 1);

	virtual void	expired(Sim::Timer *timer);

	void		at(uint64_t c, State s);
	void		sample_at(uint64_t c, State s);
	void		add_edge(uint64_t c, bool low);
	uint64_t	add_byte(uint64_t c, uint8_t v);
	void		play(After after);
	void		after_rise(uint64_t t1);
	void		bit(bool one);
	void		end_frame(unsigned int ret);
	void		finish();

	Sim::Scheduler *	m_sim;
	Sim::Timer	m_timer;
	State		m_state;
	After		m_after;
	bool		m_v100;

	uint8_t		m_cmd;
	bool		m_bus_reset;
	uint8_t		m_listen[8];
	unsigned int	m_listen_len;

	Edge		m_tx[MAX_EDGES];
	unsigned int	m_tx_count;
	unsigned int	m_tx_next;
	uint64_t	m_done_c;	/* when the routine returns */

	uint64_t	m_c;		/* the BRSET/BRCLR being run */
	uint64_t	m_release;	/* the stop bit's release */
	unsigned int	m_count;	/* loop count */
	uint8_t		m_x;		/* the low/high counter: X */
	uint8_t		m_acc;
	unsigned int	m_bits;
	uint8_t		m_data[8];
	unsigned int	m_len;
	uint8_t		m_flags;
	Result		m_result;
};

class EgretController : public AdbController, private AdbHost::Client, private Sim::Timer::Client {
public:
	struct Config {
		bool		v100;		/* 344S0100 */
		bool		type1;		/* PA5: 8 inner passes, not 9 */
		uint8_t		rate;		/* $A4: countdown, 11 */
		uint8_t		gap;		/* $A5: search gap, 15 */
		/* $A2.2: Mac OS enabled the NMI (pseudo-command at $1B11).
		 * Its default isn't known
		 */
		bool		nmi;
	};

	EgretController(AdbBus *bus, const char *name, const Config *config = nullptr);

	virtual bool	busy() const	{ return m_mac_pending || m_step == MAC; }
	virtual void	reset();
	virtual void	command(uint8_t cmd, const uint8_t *data, unsigned int len);
	virtual void	set_autopoll(bool on);
	virtual void	set_devices(const uint8_t *table, unsigned int count);
	virtual AdbHost *host()		{ return &m_host; }

	struct EgretStats {
		unsigned int	nmis;		/* Command+Power seen */
		unsigned int	resets;		/* Control+Command+Power seen */
	};
	inline const EgretStats *egret_stats() const	{ return &m_estats; }

private:
	/* What the transaction under way is for */
	enum Step {
		WAIT,		/* the countdown */
		MAC,		/* Mac OS's command */
		POLL,		/* autopoll's Talk R0 to $B3 */
		S_B4,		/* search: $B4 */
		S_LISTED,	/* search: the listed ones, going down */
		S_B3,		/* search: $B3 again */
		S_UNLISTED,	/* search: the others */
	};

	virtual void	done(AdbHost *host, uint8_t cmd, const AdbHost::Result *r);
	virtual void	expired(Sim::Timer *timer);

	void		restart(uint64_t c);
	void		schedule();
	void		talk_at(uint64_t c, Step step, unsigned int addr);
	void		search_listed(uint64_t c, bool gap);
	void		search_unlisted(uint64_t c, bool gap);
	void		make_current();
	bool		listed(unsigned int addr) const	{ return (m_devices >> addr) & 1; }
	void		target(unsigned int addr);
	bool		sniff();
	uint64_t	gap() const;

	AdbHostEgret	m_host;
	Sim::Timer	m_timer;
	Config		m_config;
	Step		m_step;

	bool		m_autopoll;	/* $A2.7 */
	uint16_t	m_devices;	/* $C9:$CA */
	unsigned int	m_b3;		/* current */
	unsigned int	m_b4;		/* previous */
	unsigned int	m_cd;		/* search: being asked */
	unsigned int	m_ce;		/* search: the responder */
	uint8_t		m_keys;		/* $A1: sniffed keys */
	uint8_t		m_rx[2];	/* $99, $9A */

	/* The countdown: the next autopoll, and where inner passes start */
	uint64_t	m_poll_c;
	uint64_t	m_base_c;
	/* When Mac OS's command started */
	uint64_t	m_mac_c;

	bool		m_talk_pending;	/* a search Talk waits for its time */
	bool		m_mac_pending;
	bool		m_mac_reset;
	uint8_t		m_mac_cmd;
	uint8_t		m_mac_data[8];
	unsigned int	m_mac_len;

	EgretStats	m_estats;
};

#endif /* __ADB_EGRET_H */
