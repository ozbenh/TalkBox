#ifndef _TDL_GPIO_H
#define _TDL_GPIO_H

#include <memory>

#include "tdl_common.h"

// XXX TODO: Find a smarter way to do the platform specific inlining
//           involving fewer macros and more compiler smarts

namespace Tdl {
	/* GPIO direction */
	typedef enum {
		gpio_input,
		gpio_output,
	} gpio_dir_t;

	/* GPIO pull: a platform without pulls ignores set_pull(), and one
	 * that has more settings offers them elsewhere
	 */
	typedef enum {
		gpio_pull_none,
		gpio_pull_up,
		gpio_pull_down,
	} gpio_pull_t;

	/*
	 * GPIO backends can be either inlined or out of line depending
	 * on the setting of the macro TDL_INLINE_GPIO.
	 *
	 * Typically inline is the way to go unless you have a need to
	 * mix and match different backends in the same program.
	 *
	 * When inlining, the implementation specific __GPIOPinXXXX
	 * is directly typedef'ed to GPIOPin
	 *
	 * When not inlining, GPIOPin is a stub class which carries a
	 * smart pointer to the real thing, which itself is a template
	 * generated class that descent from both __GPIOPin (in order
	 * to provide the interface) and from the specific __GPIOPinXXXX
	 * variant.
	 *
	 * GPIOPin is meant to be passed by value either way. The idea
	 * is that in the best case (inlined on Pi Pico), GPIPin is reduced
	 * to a single byte and all GPIO accessors are inlined.
	 */
	/* Reads the pin number out of a GPIOPin, which only the platform
	 * knows: see tdl_event_gpio.h
	 */
	class InterruptGpio;

#ifndef TDL_INLINE_GPIO
	class __GPIOPin {
	protected:
		friend class GPIOPin;
		virtual void	__set_dir(gpio_dir_t dir, bool out_val)	{ }
		virtual void	__set_pull(gpio_pull_t pull)		{ }
		virtual void	__set(bool value)			{ }
		virtual bool	__get()					{ return 0; }
	};

	class GPIOPin {
		friend class InterruptGpio;

	public:
		/* This is the non-inline fallbacks. The methods are in the
		 * controller as to avoid bloating up the vtable for each pin
		 */
		inline void	set_dir(gpio_dir_t dir, bool out_val = false)
			{
				if (m_real_pin)
					m_real_pin->__set_dir(dir, out_val);
			}
		inline void	set_pull(gpio_pull_t pull)
			{
				if (m_real_pin)
					m_real_pin->__set_pull(pull);
			}
		inline void	set(bool value)
			{
				if (m_real_pin)
					m_real_pin->__set(value);
			}
		inline bool	get()
			{
				if (m_real_pin)
					return m_real_pin->__get();
				return 0;
			}

		inline bool	is_valid()		{ return m_real_pin.get() != nullptr; }
		GPIOPin(const GPIOPin & pin) :
			m_real_pin(pin.m_real_pin)	{ }
		static GPIOPin INVALID()		{ return GPIOPin(); }
		GPIOPin() : m_real_pin(nullptr)		{ }
		GPIOPin(std::shared_ptr<__GPIOPin> real_pin)
			: m_real_pin(real_pin)		{ }
	private:
		std::shared_ptr<__GPIOPin> m_real_pin;
	};

	template <class T>
	class GPIOPinImpl : public __GPIOPin, private T {
		friend class InterruptGpio;

	public:
		using T::T;
		/* An invalid backend pin (ie, a failed lookup) converts to
		 * an invalid GPIOPin, so that is_valid() tells the truth
		 */
		operator GPIOPin () const
			{
				if (!T::is_valid())
					return GPIOPin();
				return GPIOPin(std::make_shared<GPIOPinImpl<T>>(*this));
			}
	protected:
		virtual void	__set_dir(gpio_dir_t dir, bool out_val)
			{ T::set_dir(dir, out_val); }
		virtual void	__set_pull(gpio_pull_t pull)
			{ T::set_pull(pull); }
		virtual void	__set(bool value)
			{ T::set(value); }
		virtual bool	__get()
			{ return T::get(); }
	};

#endif /* ndef(TDL_INLINE_GPIO) */

};

/* GPIO backend IDs, as numbers so that #if can compare them */
#define TDL_GPIO_LINUX		1
#define TDL_GPIO_RP2040		2
#define TDL_GPIO_SIM		3

#ifdef TDL_INLINE_GPIO
#define TDL_DEFINE_GPIO(__name)				\
	typedef __GPIOPin##__name GPIOPin##__name;	\
	typedef __GPIOPin##__name GPIOPin;

	#if TDL_INLINE_GPIO == TDL_GPIO_RP2040
		#include "tdl_gpio_rp2040.h"
	#elif TDL_INLINE_GPIO == TDL_GPIO_LINUX
		#include "tdl_gpio_linux.h"
	#elif TDL_INLINE_GPIO == TDL_GPIO_SIM
		#include "tdl_gpio_sim.h"
	#endif
#else
#define TDL_DEFINE_GPIO(__name)	typedef GPIOPinImpl<__GPIOPin##__name> GPIOPin##__name;
#endif

#endif /* _TDL_GPIO_H */


