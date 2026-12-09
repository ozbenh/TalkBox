/*
 * GPIO interrupts in the simulator (tdl_interrupt_gpio.h): a board model
 * watching the pin's net raises the interrupt when the level changes as
 * the trigger says; its core runs the handler. A level trigger raises it
 * again after each handler, for as long as the level holds.
 */
#include "tdl_interrupt_gpio.h"
#include "tdl_gpio_sim.h"
#include "tdl_sim_board.h"

using namespace Tdl;
using namespace Tdl::Sim;

struct Tdl::InterruptGpioWatch : public Model {
	InterruptGpioWatch(InterruptGpio *irq, Net *net)
		: Model(net->board()), irq(irq), pin(net, "irq", Pin::HIZ, this) { }

	virtual void tick(unsigned int reasons)
	{
		if (!irq->enabled() || pin.level() == Net::UNDEFINED)
			return;

		bool level = pin.high();
		bool was = irq->m_level;
		bool fire = false;

		irq->m_level = level;
		switch (irq->m_trigger) {
		case InterruptGpio::RISING:	fire = !was && level;	break;
		case InterruptGpio::FALLING:	fire = was && !level;	break;
		case InterruptGpio::BOTH_EDGES:	fire = was != level;	break;
		case InterruptGpio::HIGH:	fire = level;		break;
		case InterruptGpio::LOW:	fire = !level;		break;
		}
		if (fire)
			irq->raise();
	}

	InterruptGpio *	irq;
	Pin		pin;
};

/* In the simulator every pin is a simulated one */
unsigned int Tdl::InterruptGpio::pin_number(const GPIOPin &pin)
{
#ifdef TDL_INLINE_GPIO
	return pin.m_gpio;
#else
	TDL_ASSERT(pin.m_real_pin);
	const __GPIOPinSim &p =
		*static_cast<const GPIOPinImpl<__GPIOPinSim> *>(pin.m_real_pin.get());
	return p.m_gpio;
#endif
}

Tdl::InterruptGpio::InterruptGpio(GPIOPin pin, Trigger trigger)
	: m_gpio(pin_number(pin)), m_trigger(trigger), m_level(false),
	  m_watch(new InterruptGpioWatch(this, Sim::gpio_net(m_gpio)))
{
	set_source(m_watch, trigger == HIGH || trigger == LOW);
}

Tdl::InterruptGpio::~InterruptGpio()
{
	shutdown();
	delete m_watch;
}

void Tdl::InterruptGpio::hw_enable(bool on)
{
	if (on)
		m_level = Sim::gpio_net(m_gpio)->get();
}

void Tdl::InterruptGpio::hw_set_priority(unsigned int level)
{
}
