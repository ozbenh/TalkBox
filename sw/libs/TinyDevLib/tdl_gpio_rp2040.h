#ifndef _TDL_GPIO_RP2040_H
#define _TDL_GPIO_RP2040_H

#include <cstdlib>

#include <hardware/gpio.h>

#include "tdl_common.h"
#include "tdl_gpio.h"

namespace Tdl {
	class __GPIOPinRP2040 {
		friend class InterruptGpio;

	public:
		/* Fast path, pin is passed by value */
		inline void	set_dir(gpio_dir_t dir, bool out_val = false) const
		{
			if (dir == gpio_output)
				::gpio_put(m_gpio, out_val);
			::gpio_set_dir(m_gpio, dir == gpio_output);
		}
		inline void	set_pull(gpio_pull_t pull) const
			{
				::gpio_set_pulls(m_gpio, pull == gpio_pull_up,
						 pull == gpio_pull_down);
			}
		inline void	set(bool value) const
			{ ::gpio_put(m_gpio, value); }
		inline bool	get() const
			{ return ::gpio_get(m_gpio); }

		inline bool	is_valid() const
			{ return m_gpio >= 0; }

		__GPIOPinRP2040(unsigned int gpio_no, gpio_dir_t dir = gpio_input, bool out_val = false)
			: m_gpio(gpio_no)
			{
				if (is_valid())
					set_dir(dir, out_val);
			}
		static __GPIOPinRP2040 INVALID() { return __GPIOPinRP2040(-1); }
	private:
		/* This is the only data, keep it small. Explicitly signed:
		 * plain char is unsigned on ARM, which made INVALID() valid
		 */
		signed char m_gpio;
	};

	TDL_DEFINE_GPIO(RP2040);
};

#endif /* _TDL_GPIO_RP2040_H */
