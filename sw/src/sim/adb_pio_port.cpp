/*
 * The TalkBox board's wiring to the ADB line (adb_pio_port.h)
 */
#include "tdl_gpio_sim.h"

#include "adb_pio_port.h"

static Sim::Pin::State drive(bool level)
{
	return level ? Sim::Pin::DRIVE_HIGH : Sim::Pin::DRIVE_LOW;
}

AdbPioPort::AdbPioPort(AdbBus *bus, const char *name, unsigned int rx_pin, unsigned int tx_pin)
	: AdbBus::Port(bus, name), Sim::Model(Sim::Board::get()),
	  m_rx(Sim::gpio_net(rx_pin), "adb.q1", drive(bus->level())),
	  m_tx(Sim::gpio_net(tx_pin), "adb.q2", Sim::Pin::HIZ, this)
{
}

void AdbPioPort::edge(Sim::time_ps_t t, bool level)
{
	m_rx.set(drive(level));
}

void AdbPioPort::tick(unsigned int reasons)
{
	pull(m_tx.high());
}
