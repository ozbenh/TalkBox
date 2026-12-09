#ifndef __ADB_CONTROLLER_H
#define __ADB_CONTROLLER_H

/*
 * The Mac's ADB controller, as Mac OS sees it: it runs Mac OS's commands
 * on the bus, and polls the devices by itself (autopoll), reporting what
 * they send. How and when it polls is the controller's own policy; the
 * Mac side of the interface is high level and untimed, since on a real
 * Mac its timing isn't deterministic anyway.
 *
 * Each controller owns its transceiver (adb_host.h):
 * - SpecController: Apple's documented behaviour on the spec transceiver:
 *   Talk R0 to the active device every 11 ms; after an SRQ, the other
 *   listed devices in turn until one has data, which becomes active.
 * - EgretController (adb_egret.h): Egret's firmware.
 *
 * One Mac OS command at a time: command() only when !busy(); its end is
 * told with command_done(). Autopoll goes on in between.
 */

#include <cstdint>

#include "tdl_common.h"

#include "sim.h"
#include "adb_bus.h"
#include "adb_host.h"

class AdbController {
public:
	class Client {
	public:
		/* A Mac OS command is over (cmd 0 and !talk for a reset) */
		virtual void	command_done(uint8_t cmd, const AdbHost::Result *r) = 0;
		/* Autopoll got data from addr */
		virtual void	report(unsigned int addr, const uint8_t *data, unsigned int len) = 0;
	protected:
		~Client() { }
	};

	AdbController() : m_client(nullptr) { }
	virtual ~AdbController() { }

	inline void	set_client(Client *client)	{ m_client = client; }

	/* A Mac OS command under way or waiting */
	virtual bool	busy() const = 0;

	/* A bus reset */
	virtual void	reset() = 0;

	/* A command, with Listen's data */
	virtual void	command(uint8_t cmd, const uint8_t *data, unsigned int len) = 0;

	virtual void	set_autopoll(bool on) = 0;

	/* Mac OS's device table: the addresses in use, in its order */
	virtual void	set_devices(const uint8_t *table, unsigned int count) = 0;

	virtual AdbHost *host() = 0;

	struct Stats {
		unsigned int	polls;		/* autopoll Talks, the SRQ search's included */
		unsigned int	srqs;		/* autopoll Talks that saw an SRQ */
		unsigned int	errors;		/* transactions in error */
		const char *	last_error;
	};
	inline const Stats *stats() const	{ return &m_stats; }

protected:
	Client *	m_client;
	Stats		m_stats = {};
};

class SpecController : public AdbController, private AdbHost::Client, private Sim::Timer::Client {
public:
	SpecController(AdbBus *bus, const char *name);

	virtual bool	busy() const	{ return m_mac_pending || m_mac_running; }
	virtual void	reset();
	virtual void	command(uint8_t cmd, const uint8_t *data, unsigned int len);
	virtual void	set_autopoll(bool on);
	virtual void	set_devices(const uint8_t *table, unsigned int count);
	virtual AdbHost *host()		{ return &m_host; }

private:
	virtual void	done(AdbHost *host, uint8_t cmd, const AdbHost::Result *r);
	virtual void	expired(Sim::Timer *timer);

	void		next();
	unsigned int	next_listed(unsigned int from) const;

	AdbHostSpec	m_host;
	Sim::Timer	m_timer;

	/* Mac OS's command */
	bool		m_mac_pending;
	bool		m_mac_running;
	bool		m_mac_reset;
	uint8_t		m_mac_cmd;
	uint8_t		m_mac_data[8];
	unsigned int	m_mac_len;

	bool		m_autopoll;
	uint16_t	m_devices;
	unsigned int	m_active;
	bool		m_searching;	/* polling the others after an SRQ */
	unsigned int	m_search;
	unsigned int	m_searched;
};

#endif /* __ADB_CONTROLLER_H */
