/*
 * TalkBox's LocalTalk line driver in the simulator (lt_driver.h)
 */
#include "tdl_gpio_sim.h"

#include "lt_driver.h"

LtDriver::LtDriver(Sim::Board *board, unsigned int txd_pin, unsigned int enable_pin,
		   LtPair *pair)
	: Sim::Model(board),
	  m_txd(Sim::gpio_net(txd_pin), "lt.txd", Sim::Pin::HIZ, this, true),
	  m_enable(Sim::gpio_net(enable_pin), "lt.de", Sim::Pin::HIZ, this, true),
	  m_pair(pair), m_on(false)
{
}

/* The data pin moves for either pair: only drive this one while its enable is on, so the
 * Mac's driver keeps the pair otherwise
 */
void LtDriver::tick(unsigned int reasons)
{
	bool on = m_enable.high();

	if (!on && !m_on)
		return;
	m_on = on;
	m_pair->drive(on, m_txd.high());
}
