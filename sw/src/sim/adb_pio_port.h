#ifndef __ADB_PIO_PORT_H
#define __ADB_PIO_PORT_H

/*
 * The TalkBox board's wiring to the ADB line, in the simulator: the
 * chip's transmit pin drives a transistor that pulls the line low while
 * the pin is high (Q2), and the receive pin reads the line, 1 = high
 * (through Q1). A board model on the two pins' nets.
 */

#include "tdl_sim_board.h"

#include "sim.h"

#include "adb_bus.h"

class AdbPioPort : public AdbBus::Port, private Sim::Model {
public:
	/* name: for the trace */
	AdbPioPort(AdbBus *bus, const char *name, unsigned int rx_pin, unsigned int tx_pin);

	virtual void	edge(Sim::time_ps_t t, bool level);

private:
	/* The transmit pin changed */
	virtual void	tick(unsigned int reasons);

	Sim::Pin	m_rx;
	Sim::Pin	m_tx;
};

#endif /* __ADB_PIO_PORT_H */
