#ifndef _TDL_INTERRUPT_GPIO_H
#define _TDL_INTERRUPT_GPIO_H

/*
 * A GPIO interrupt (tdl_interrupt.h): the pin and what triggers it.
 *
 * Every trigger is offered; a platform that lacks one fails with an
 * assertion when the interrupt is enabled. TDL finds the object when the
 * platform's vector fires and acknowledges edges before calling
 * handler(); a level keeps firing for as long as it is held, so the
 * handler must remove its cause (or disable the interrupt).
 *
 * The caller sets the pin up (direction, pull) first. Created disabled.
 *
 * On the Pico: a raw handler on the GPIO vector of the core that creates
 * it, for the pins in use only, so that the SDK's default GPIO callback
 * keeps working for the others; one interrupt per pin. In the
 * simulator: a board model watching the pin's net raises it.
 */

#include "tdl_common.h"
#include "tdl_gpio.h"
#include "tdl_interrupt.h"

namespace Tdl {

	class InterruptGpio : public Interrupt {
	public:
		enum Trigger {
			RISING,
			FALLING,
			BOTH_EDGES,
			HIGH,
			LOW,
		};

		InterruptGpio(GPIOPin pin, Trigger trigger);
		virtual ~InterruptGpio();

		inline Trigger	trigger() const	{ return m_trigger; }

	protected:
		virtual void	hw_enable(bool on);
		virtual void	hw_set_priority(unsigned int level);

	private:
		/* The pin's number on the platform, which only the platform
		 * code knows, as a friend of its GPIO classes
		 */
		static unsigned int pin_number(const GPIOPin &pin);

		unsigned int	m_gpio;
		Trigger		m_trigger;
		/* Simulator: the level last seen, for edges, and the board
		 * model watching the pin's net
		 */
		bool		m_level;
#if TDL_PLATFORM == TDL_PLATFORM_SIM
		friend struct InterruptGpioWatch;
		struct InterruptGpioWatch *m_watch;
#endif
	};
};

#endif /* _TDL_INTERRUPT_GPIO_H */
