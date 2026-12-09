/*
 * A LocalTalk pair in the simulator (lt_pair.h)
 */
#include "tdl_gpio_sim.h"

#include "lt_pair.h"

LtPair::LtPair(unsigned int pin)
	: m_on(false), m_level(true),
	  m_out(Sim::gpio_net(pin), "lt.rx", Sim::Pin::DRIVE_HIGH), m_listener(nullptr)
{
}

void LtPair::drive(bool on, bool level)
{
	bool was = this->level();

	m_on = on;
	m_level = level;
	m_out.set(this->level() ? Sim::Pin::DRIVE_HIGH : Sim::Pin::DRIVE_LOW);
	if (m_listener && this->level() != was)
		m_listener->pair_changed(this->level());
}
