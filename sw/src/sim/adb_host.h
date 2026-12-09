#ifndef __ADB_HOST_H
#define __ADB_HOST_H

/*
 * The Mac's side of the ADB line: a controller's transceiver. It sends
 * commands and Listen data with its own timings, and receives a device's
 * reply the way that controller does. What to send, and when, is the
 * controller's and Mac OS's business (adb_controller.h, adb_manager.h).
 *
 * AdbHost is what they all offer; each controller is a subclass with its
 * own code: AdbHostSpec here, AdbHostEgret (adb_egret.h).
 *
 * AdbHostSpec follows Apple's specification (Guide to the Macintosh
 * Family Hardware, table 8-14), held strictly: a
 * reply that starts outside the Tlt window, or whose cells, bits or stop
 * bit are out of tolerance, is an error.
 *
 * One transaction at a time. Each ends with the client's done(), from
 * which the next may be started.
 */

#include <cstdint>

#include "tdl_common.h"

#include "sim.h"
#include "adb_bus.h"

struct AdbHostTiming {
	const char *	name;

	/* What the host sends */
	Sim::time_ps_t	attention;
	Sim::time_ps_t	sync;
	Sim::time_ps_t	cell;		/* a bit */
	Sim::time_ps_t	low_0;		/* a 0's low part */
	Sim::time_ps_t	low_1;		/* a 1's low part */
	Sim::time_ps_t	stop;
	Sim::time_ps_t	reset;
	Sim::time_ps_t	listen_tlt;	/* line rise to the host's start bit */

	/* SRQ: the line still low this long after the host released its
	 * stop bit. It must rise within srq_max of the release.
	 */
	Sim::time_ps_t	srq_sample;
	Sim::time_ps_t	srq_max;

	/* A reply's start bit falls in this window after the line rose */
	Sim::time_ps_t	tlt_min;
	Sim::time_ps_t	tlt_max;

	/* A reply ends when the line stays high this long after a rise */
	Sim::time_ps_t	frame_end;

	/* Tolerances on a reply, checked when not 0: the cell, a bit's low
	 * part as a percentage of its cell, the stop bit
	 */
	Sim::time_ps_t	cell_min, cell_max;
	unsigned int	low_1_min_pct, low_1_max_pct;
	unsigned int	low_0_min_pct, low_0_max_pct;
	Sim::time_ps_t	stop_min, stop_max;
};

extern const AdbHostTiming ADB_HOST_SPEC;

class AdbHost : public AdbBus::Port {
public:
	struct Result {
		enum Status {
			OK,		/* done; a Talk got its data, or 0 bytes */
			NO_REPLY,	/* a Talk nobody answered */
			ERROR,		/* see error */
		}		status;
		bool		srq;	/* someone asked for service */
		uint8_t		data[8];
		unsigned int	len;
		const char *	error;
	};

	class Client {
	public:
		virtual void	done(AdbHost *host, uint8_t cmd, const Result *r) = 0;
	protected:
		~Client() { }
	};

	AdbHost(AdbBus *bus, const char *name) : AdbBus::Port(bus, name), m_client(nullptr) { }

	/* Who is told when a transaction is over */
	inline void	set_client(Client *client)	{ m_client = client; }

	virtual bool	busy() const = 0;

	/* A bus reset: the line low for the controller's reset time. cmd
	 * is 0 in done()
	 */
	virtual void	reset() = 0;

	/* Any command, with Listen's data (2 to 8 bytes) */
	virtual void	command(uint8_t cmd, const uint8_t *data, unsigned int len) = 0;

	inline void	talk(unsigned int addr, unsigned int reg)
		{ command(talk_cmd(addr, reg), nullptr, 0); }
	inline void	listen(unsigned int addr, unsigned int reg, const uint8_t *data, unsigned int len)
		{ command(listen_cmd(addr, reg), data, len); }
	inline void	flush(unsigned int addr)	{ command((addr << 4) | 0x01, nullptr, 0); }
	inline void	send_reset()			{ command(0x00, nullptr, 0); }

	static inline uint8_t talk_cmd(unsigned int addr, unsigned int reg)
		{ return (addr << 4) | 0x0c | reg; }
	static inline uint8_t listen_cmd(unsigned int addr, unsigned int reg)
		{ return (addr << 4) | 0x08 | reg; }
	static inline bool is_talk(uint8_t cmd)		{ return (cmd & 0x0c) == 0x0c; }
	static inline bool is_listen(uint8_t cmd)	{ return (cmd & 0x0c) == 0x08; }

	/* The last transaction over: its command and its result */
	inline uint8_t	last_cmd() const		{ return m_last_cmd; }
	inline const Result *last_result() const	{ return &m_last; }

protected:
	inline void	done(uint8_t cmd, const Result *r)
	{
		m_last_cmd = cmd;
		m_last = *r;
		if (m_client)
			m_client->done(this, cmd, r);
	}

	Client *	m_client;
	uint8_t		m_last_cmd = 0;
	Result		m_last = {};
};

class AdbHostSpec : public AdbHost, private Sim::Timer::Client {
public:
	AdbHostSpec(AdbBus *bus, const char *name, const AdbHostTiming *timing = &ADB_HOST_SPEC);

	virtual bool	busy() const	{ return m_state != IDLE; }
	virtual void	reset();
	virtual void	command(uint8_t cmd, const uint8_t *data, unsigned int len);

private:
	enum State {
		IDLE,
		SENDING,	/* playing segments */
		AFTER_STOP,	/* waiting for the SRQ sample */
		SRQ,		/* SRQ seen: waiting for the line to rise */
		WAIT_START,	/* Talk: waiting for the reply's start bit */
		RECEIVING,
		LISTEN_TLT,	/* Listen: waiting to send the data */
	};

	enum Next {
		NEXT_AFTER_STOP,	/* the command's stop bit is over */
		NEXT_DONE,		/* the transaction is over */
	};

	static const unsigned int MAX_SEGMENTS = 2 + 2 * (1 + 64 + 1) + 2;
	static const unsigned int MAX_EDGES = 1 + 64 + 1 + 1;

	virtual void	expired(Sim::Timer *timer);
	virtual void	edge(Sim::time_ps_t t, bool level);

	void		add(bool low, Sim::time_ps_t length);
	void		add_bits(const uint8_t *data, unsigned int bits);
	void		play(Next next);
	void		after_rise();
	void		decode();
	void		error(const char *what);
	void		finish(Result::Status status);

	Sim::Scheduler *	m_sim;
	const AdbHostTiming *m_t;
	State		m_state;
	Sim::Timer	m_timer;

	uint8_t		m_cmd;
	bool		m_bus_reset;
	uint8_t		m_listen[8];
	unsigned int	m_listen_len;

	/* Segments to play */
	struct Segment {
		bool		low;
		Sim::time_ps_t	length;
	};
	Segment		m_seg[MAX_SEGMENTS];
	unsigned int	m_seg_count;
	unsigned int	m_seg_next;
	Next		m_next;

	Sim::time_ps_t	m_release;	/* the stop bit's release */
	Sim::time_ps_t	m_rise;		/* the line's rise after it */

	/* The reply's edges */
	Sim::time_ps_t	m_fall[MAX_EDGES];
	Sim::time_ps_t	m_rise_at[MAX_EDGES];
	unsigned int	m_falls;
	unsigned int	m_rises;

	Result		m_result;
};

#endif /* __ADB_HOST_H */
