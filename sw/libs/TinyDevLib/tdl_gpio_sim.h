#ifndef _TDL_GPIO_SIM_H
#define _TDL_GPIO_SIM_H

/*
 * Simulated GPIOs, for TDL_PLATFORM_SIM: the chip's pads, on the board
 * (tdl_sim_board.h). Pins are numbers from 0 to TDL_SIM_GPIO_COUNT - 1.
 *
 * Each GPIO has a net, the wire on its pad (Sim::gpio_net()), and the
 * chip's pin on it, which GPIOPinSim sets: driven to its value while it
 * is an output; otherwise released, or pulled as set_pull() asked. Its
 * level, get(), is the net's, worked out from all its pins: what board
 * models attached to the net drive counts as much as the chip.
 *
 * A simulated chip's model can give a pad to one of its peripherals
 * (gpio_set_function()): the peripheral then drives it, or releases it
 * (gpio_set_peripheral()), and what the program sets no longer reaches
 * the pad, as with a chip's function select. The pulls stay.
 *
 * The board must exist before any GPIOPinSim is used (Tdl::run() creates
 * it). Inline (TDL_INLINE_GPIO=TDL_GPIO_SIM: GPIOPin is GPIOPinSim), or
 * through the generic GPIOPin.
 */

#include "tdl_common.h"
#include "tdl_gpio.h"

#define TDL_SIM_GPIO_COUNT	64

namespace Tdl {
	class __GPIOPinSim {
		friend class InterruptGpio;

	public:
		void		set_dir(gpio_dir_t dir, bool out_val = false) const;
		void		set_pull(gpio_pull_t pull) const;
		void		set(bool value) const;
		bool		get() const;

		inline bool	is_valid() const
			{ return m_gpio >= 0; }

		__GPIOPinSim(unsigned int gpio_no, gpio_dir_t dir = gpio_input, bool out_val = false);
		static __GPIOPinSim INVALID() { return __GPIOPinSim(~0u); }
	private:
		int m_gpio;
	};

	TDL_DEFINE_GPIO(Sim);

	namespace Sim {
		class Net;

		/* The net on a GPIO's pad, for board models to attach
		 * their pins to. nullptr for a GPIO the chip doesn't have.
		 */
		Net *	gpio_net(unsigned int gpio);

		/* For chip models: who drives the pad. GPIO_FUNC_SIO, the
		 * program (GPIOPinSim); a peripheral, 1 to 3
		 */
		static const unsigned int GPIO_FUNC_SIO = 0;
		void		gpio_set_function(unsigned int gpio, unsigned int func);
		unsigned int	gpio_function(unsigned int gpio);

		/* A peripheral that has the pad: drive it to out while oe,
		 * else release it
		 */
		void		gpio_set_peripheral(unsigned int gpio, bool out, bool oe);
	};
};

#endif /* _TDL_GPIO_SIM_H */
