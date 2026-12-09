#ifndef __LT_DRIVER_H
#define __LT_DRIVER_H

/*
 * TalkBox's LocalTalk line driver in the simulator: it watches the
 * chip's data pin and one pair's enable pin (net/localtalk/tx.pio), and
 * drives that pair while the enable is high, to the data's level. An
 * undriven pin counts as low, so the driver stays off until Tx gives the
 * pads to the PIO. While the enable is low, it leaves the pair to the
 * Mac's driver (scc_tx.h).
 */

#include "tdl_sim_board.h"

#include "sim.h"
#include "lt_pair.h"

class LtDriver : public Sim::Model {
public:
	LtDriver(Sim::Board *board, unsigned int txd_pin, unsigned int enable_pin, LtPair *pair);

private:
	virtual void	tick(unsigned int reasons);

	Sim::Pin	m_txd;
	Sim::Pin	m_enable;
	LtPair *	m_pair;
	bool		m_on;
};

#endif /* __LT_DRIVER_H */
