#ifndef _TDL_GPIO_LINUX_H
#define _TDL_GPIO_LINUX_H

#include <cstdlib>
#include <memory>
#include <list>

#include <gpiod.h>

#include "tdl_common.h"
#include "tdl_gpio.h"

/*
 * Version of libgpiod (should be set by build system)
 *
 * Note: If it doesn't have config, set_dir will be ... messy
 */
#ifndef TDL_GPIO_LINUX_GPIOD_VERSION
#define TDL_GPIO_LINUX_GPIOD_VERSION	0x10004 /* Default to version 1.4 */
#endif

#if TDL_GPIO_LINUX_GPIOD_VERSION >= 0x10005
#define TDL_GPIO_LINUX_HAS_CONFIG	1
#define TDL_GPIO_LINUX_HAS_REF		1
#else
#define TDL_GPIO_LINUX_HAS_CONFIG	0
#define TDL_GPIO_LINUX_HAS_REF		0
#endif

namespace Tdl {
	class GPIOControllerLinux  {
		friend class __GPIOPinLinux;
	protected:
		GPIOControllerLinux(struct gpiod_chip *chip);
	private:
		GPIOControllerLinux(struct gpiod_chip *chip, const char *name);

		/* This wraps ctrl and pin in a way that GPIOPinLinux can reference
		 * via a shared_ptr, to deal with lifetime when GPIOPin itself is
		 * passed by value everywhere
		 */
		class PinWrapper {
		public:
			PinWrapper(GPIOControllerLinux * ctrl, struct gpiod_line * line);
			~PinWrapper();
			
			GPIOControllerLinux *	m_ctrl;
			struct gpiod_line *	m_gpio;
		};

		std::shared_ptr<PinWrapper>
			__get_gpio(struct gpiod_line * line,
				   GPIOControllerLinux * ctrl,
				   const struct gpiod_line_request_config * config,
				   bool outa_val);
		static std::shared_ptr<PinWrapper>
			get_gpio(const char *name, const char *controller,
				 const struct gpiod_line_request_config * config,
				 bool out_val);
		static std::shared_ptr<PinWrapper>
			get_gpio(unsigned int index, const char *controller,
				 const struct gpiod_line_request_config * config,
				 bool out_val);
		static std::shared_ptr<PinWrapper>
			get_gpio(struct gpiod_line *line);

		static GPIOControllerLinux *	get_controller(const char *controller);
		void				put();
		
		struct gpiod_chip *	m_chip;
		int			m_use;
		const char *		m_name;
#if !TDL_GPIO_LINUX_HAS_REF
		bool			m_chip_ours;
#endif
	
		static std::list<GPIOControllerLinux *> s_controllers;
	};

	class __GPIOPinLinux {
		friend class GPIOControllerLinux;
	public:
		void		set_dir(gpio_dir_t dir, bool out_val = false) const;

		/* Not supported here: the line's bias is set when it is
		 * requested, if at all
		 */
		inline void	set_pull(gpio_pull_t pull) const { }

		inline void	set(bool value) const
			{ gpiod_line_set_value(m_pin->m_gpio, value); }

		inline bool	get() const
			/* Return True on error, whatever works.... */
			{ return gpiod_line_get_value(m_pin->m_gpio) != 0; }

		inline bool	is_valid() const
			{ return m_pin != nullptr; }

		// XXX TODO: Make these simpler, pass gpio_dir_t instead and leave
		//           the more convoluted configs to the lower level
		//           "struct gpiod_line *" constructor  (or provide both sets)

		/* Request a GPIO by name with a given config and default value */
		__GPIOPinLinux(const char *name, const char *controller,
			       const struct gpiod_line_request_config * config = nullptr,
			       bool out_val = false)
			{
				m_pin = GPIOControllerLinux::get_gpio(name, controller,
								      config, out_val);
			}

		/* Request a GPIO by index with a given config and default value */
		__GPIOPinLinux(unsigned int index, const char *controller,
			       const struct gpiod_line_request_config * config = nullptr,
			       bool out_val = false)
			{
				m_pin = GPIOControllerLinux::get_gpio(index, controller,
								      config, out_val);
			}

		/* Wrap an existing gpiod_line for use by TDL. It's assumed to have already
		 * been requested / configured by the caller
		 */
		__GPIOPinLinux(struct gpiod_line *line)
			: m_pin(GPIOControllerLinux::get_gpio(line)) { }

		__GPIOPinLinux(const __GPIOPinLinux &p) : m_pin(p.m_pin) { }

		static __GPIOPinLinux INVALID() { return __GPIOPinLinux(); }

	private:
		__GPIOPinLinux() { }

		std::shared_ptr<Tdl::GPIOControllerLinux::PinWrapper> m_pin;
	};

	TDL_DEFINE_GPIO(Linux)

};

#endif /* _TDL_GPIO__H */
