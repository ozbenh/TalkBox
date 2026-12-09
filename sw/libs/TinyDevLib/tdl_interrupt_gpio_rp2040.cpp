/*
 * GPIO interrupts on the Pico (tdl_interrupt_gpio.h): a raw handler on
 * the GPIO vector, for the pins in use only.
 */
#include "hardware/gpio.h"
#include "hardware/irq.h"

#include "tdl_interrupt_gpio.h"
#include "tdl_gpio_rp2040.h"

using namespace Tdl;

static const uint32_t EDGES = GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL;

/* Per pin: its interrupt, and the events it is enabled for */
static InterruptGpio *s_gpios[NUM_BANK0_GPIOS];
static uint32_t s_events[NUM_BANK0_GPIOS];
static uint64_t s_mask;

static uint32_t trigger_events(InterruptGpio::Trigger trigger)
{
	switch (trigger) {
	case InterruptGpio::RISING:	return GPIO_IRQ_EDGE_RISE;
	case InterruptGpio::FALLING:	return GPIO_IRQ_EDGE_FALL;
	case InterruptGpio::BOTH_EDGES:	return EDGES;
	case InterruptGpio::HIGH:	return GPIO_IRQ_LEVEL_HIGH;
	case InterruptGpio::LOW:	return GPIO_IRQ_LEVEL_LOW;
	}
	return 0;
}

static void irq_handler(void)
{
	for (unsigned int gpio = 0; gpio < NUM_BANK0_GPIOS; gpio++) {
		if (!(s_mask & (1ull << gpio)) || !s_events[gpio])
			continue;
		uint32_t ev = gpio_get_irq_event_mask(gpio) & s_events[gpio];
		if (!ev)
			continue;
		/* Levels can't be acknowledged: they hold until cleared */
		if (ev & EDGES)
			gpio_acknowledge_irq(gpio, ev & EDGES);
		s_gpios[gpio]->fire();
	}
}

static void set_handler_mask(uint64_t mask)
{
	if (s_mask) {
#if NUM_BANK0_GPIOS > 32
		gpio_remove_raw_irq_handler_masked64(s_mask, irq_handler);
#else
		gpio_remove_raw_irq_handler_masked((uint32_t)s_mask, irq_handler);
#endif
	}
	s_mask = mask;
	if (s_mask) {
#if NUM_BANK0_GPIOS > 32
		gpio_add_raw_irq_handler_masked64(s_mask, irq_handler);
#else
		gpio_add_raw_irq_handler_masked((uint32_t)s_mask, irq_handler);
#endif
	}
}

unsigned int Tdl::InterruptGpio::pin_number(const GPIOPin &pin)
{
#ifdef TDL_INLINE_GPIO
	return pin.m_gpio;
#else
	TDL_ASSERT(pin.m_real_pin);
	const __GPIOPinRP2040 &p =
		*static_cast<const GPIOPinImpl<__GPIOPinRP2040> *>(pin.m_real_pin.get());
	return p.m_gpio;
#endif
}

Tdl::InterruptGpio::InterruptGpio(GPIOPin pin, Trigger trigger)
	: m_gpio(pin_number(pin)), m_trigger(trigger), m_level(false)
{
	TDL_ASSERT(m_gpio < NUM_BANK0_GPIOS && !s_gpios[m_gpio]);

	s_gpios[m_gpio] = this;
	set_handler_mask(s_mask | (1ull << m_gpio));
}

Tdl::InterruptGpio::~InterruptGpio()
{
	shutdown();
	set_handler_mask(s_mask & ~(1ull << m_gpio));
	s_gpios[m_gpio] = nullptr;
}

void Tdl::InterruptGpio::hw_enable(bool on)
{
	uint32_t events = trigger_events(m_trigger);

	if (on) {
		/* An edge from before it was enabled doesn't count */
		gpio_acknowledge_irq(m_gpio, EDGES);
		s_events[m_gpio] = events;
		gpio_set_irq_enabled(m_gpio, events, true);
		irq_set_enabled(IO_IRQ_BANK0, true);
	} else {
		gpio_set_irq_enabled(m_gpio, events, false);
		s_events[m_gpio] = 0;
	}
}

void Tdl::InterruptGpio::hw_set_priority(unsigned int level)
{
	/* The GPIOs share one vector, and so its priority */
	irq_set_priority(IO_IRQ_BANK0, nvic_priority(level));
}
