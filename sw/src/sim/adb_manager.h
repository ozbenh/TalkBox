#ifndef __ADB_MANAGER_H
#define __ADB_MANAGER_H

/*
 * Mac OS's ADB Manager, on top of a controller (adb_controller.h): a bus
 * reset, address resolution, then autopoll, with the device table and
 * the Listens Mac OS sends. Address resolution follows Apple's
 * documented procedure, the only one known for these Macs:
 * - Talk R3 to addresses 1 to 15, to find which are in use;
 * - for each one in use: move whoever answers there to the highest free
 *   address (Listen R3, handler $FE: only a device that saw no collision
 *   obeys), check it answers there, and ask the old address again, until
 *   nobody answers; then move the last one moved back.
 * Then the controller is given the addresses in use and autopolls.
 *
 * The SE_ROM procedure is the Mac SE ROM's own (its $403306, $403C7E):
 * Talk R3 to addresses 0 to 15; then exactly 50 passes over the
 * addresses in use, in ascending order: move whoever answers to the
 * highest free address and ask the old one again; if it answers, keep
 * the moved one there, else move it back and check where it was moved.
 * Its device table lists the addresses in the order they were found (a
 * device moved off a shared address gets a new entry at the end). Then
 * entries for a keyboard at 2 and a mouse at 3 are added at the end if
 * missing (handler 1), and autopoll starts. The ROM probes right after
 * the reset, with no settling time.
 *
 * What autopoll gets is passed on to the listener, with the address;
 * and, if it wants them, a line for each thing done: the reset, the
 * address resolution's steps, the device table, Listens, errors.
 */

#include <cstdint>

#include "tdl_common.h"

#include "sim.h"
#include "adb_controller.h"

class AdbManager : private AdbController::Client, private Sim::Timer::Client {
public:
	class Listener {
	public:
		virtual void	data(AdbManager *mgr, unsigned int addr,
				     const uint8_t *data, unsigned int len) = 0;
		/* A line, no newline: what it does, sends, or gets back */
		enum Kind {
			DOES,
			SENDS,
			GETS,
		};
		virtual void	log(AdbManager *mgr, Kind kind, const char *line) { }
	protected:
		~Listener() { }
	};

	struct Device {
		bool		present;
		unsigned int	orig;		/* where it was found */
		unsigned int	handler;
	};

	struct Stats {
		unsigned int	resolutions;	/* address resolutions done */
		unsigned int	errors;		/* Mac OS commands in error */
		const char *	last_error;
	};

	enum Procedure {
		DOCUMENTED,	/* Apple's documented procedure */
		SE_ROM,		/* the Mac SE ROM's */
	};

	AdbManager(Sim::Scheduler *sim, AdbController *ctl, Listener *listener,
		   Procedure procedure = DOCUMENTED);

	/* Reset the bus, resolve addresses, then autopoll */
	void		start();

	/* Autopolling: address resolution is over */
	inline bool	ready() const	{ return m_phase == POLLING; }

	/* Devices by address, after resolution */
	inline const Device *device(unsigned int addr) const { return &m_dev[addr & 15]; }

	/* A Listen to send (LEDs, for one). Up to 4 waiting */
	void		listen(unsigned int addr, unsigned int reg, const uint8_t *data, unsigned int len);

	inline const Stats *stats() const	{ return &m_stats; }
	inline AdbController *controller()	{ return m_ctl; }

private:
	enum Phase {
		IDLE,
		RESETTING,
		PROBING,	/* Talk R3 at each address */
		MOVING,		/* resolving one address in use */
		SE_PASSES,	/* the SE ROM's passes */
		POLLING,
	};

	/* Steps of the SE ROM's passes, at address m_probe */
	enum SeStep {
		SE_MOVE,	/* sent Listen R3 moving one to m_to */
		SE_ASK,		/* sent Talk R3 at the old address */
		SE_BACK,	/* sent Listen R3 moving it back */
		SE_CHECK,	/* sent Talk R3 at m_to */
	};

	/* Steps of resolving one address */
	enum Move {
		MV_LISTEN,	/* sent Listen R3 to move one to m_to */
		MV_CHECK,	/* sent Talk R3 at m_to */
		MV_AGAIN,	/* sent Talk R3 at the old address */
		MV_BACK,	/* sent Listen R3 moving the last one back */
	};

	struct Pending {
		uint8_t		cmd;
		uint8_t		data[8];
		unsigned int	len;
	};

	virtual void	command_done(uint8_t cmd, const AdbHost::Result *r);
	virtual void	report(unsigned int addr, const uint8_t *data, unsigned int len);
	virtual void	expired(Sim::Timer *timer);

	void		next_probe();
	void		next_resolve();
	void		move_one();
	int		free_address() const;
	void		send_pending();
	void		finish();
	void		se_next();
	void		se_move();
	void		table_add(unsigned int addr);
	void		log(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
	void		log(Listener::Kind kind, const char *fmt, ...)
				__attribute__((format(printf, 3, 4)));
	void		command(uint8_t cmd, const uint8_t *data, unsigned int len);

	AdbController *	m_ctl;
	Listener *	m_listener;
	Procedure	m_procedure;
	Sim::Timer	m_timer;
	Phase		m_phase;
	bool		m_restart;	/* start() came while a command ran */

	Device		m_dev[16];
	bool		m_in_use[16];	/* answered the probe */
	unsigned int	m_probe;	/* address being probed or resolved */
	Move		m_move;
	int		m_to;		/* where the current one is going */
	int		m_last;		/* where the last one moved went */
	unsigned int	m_moves;	/* tried at this address */

	/* The SE ROM's passes */
	SeStep		m_se_step;
	unsigned int	m_pass;
	uint16_t	m_work;		/* addresses in use */

	/* The device table given to the controller, in order */
	uint8_t		m_table[16];
	unsigned int	m_table_count;

	Pending		m_pending[4];
	unsigned int	m_pending_count;

	Stats		m_stats;
};

#endif /* __ADB_MANAGER_H */
