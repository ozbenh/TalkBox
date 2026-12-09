#include "tdl_gpio_linux.h"

#include <cstring>

using namespace Tdl;
using namespace std;

std::list<GPIOControllerLinux *> Tdl::GPIOControllerLinux::s_controllers;

Tdl::GPIOControllerLinux::PinWrapper::PinWrapper(GPIOControllerLinux * ctrl, struct gpiod_line * line)
	: m_ctrl(ctrl), m_gpio(line)
{ }

Tdl::GPIOControllerLinux::PinWrapper::~PinWrapper()
{
	/* No controller when wrapping a line the caller requested itself */
	if (m_ctrl)
		m_ctrl->put();
}

Tdl::GPIOControllerLinux::GPIOControllerLinux(struct gpiod_chip *chip)
	:
#if TDL_GPIO_LINUX_HAS_REF
	m_chip(gpiod_chip_ref(chip)),
#else
	m_chip(chip),
	m_chip_ours(false),
#endif
	m_name(gpiod_chip_name(chip)),
	m_use(1)
{
	s_controllers.push_back(this);
}

Tdl::GPIOControllerLinux::GPIOControllerLinux(struct gpiod_chip *chip, const char *name)
	: m_chip(chip),
#if !TDL_GPIO_LINUX_HAS_REF
	/* This is the constructor used when we opened the chip ourselves */
	m_chip_ours(true),
#endif
	  m_name(name),
	  m_use(1)
{
	s_controllers.push_back(this);
}

GPIOControllerLinux * Tdl::GPIOControllerLinux::get_controller(const char *controller)
{
	for (GPIOControllerLinux *ctrl : s_controllers) {
		if (ctrl->m_name && !std::strcmp(controller, ctrl->m_name)) {
			ctrl->m_use++;
			return ctrl;
		}
	}
	struct gpiod_chip * chip = gpiod_chip_open_lookup(controller);
	if (!chip)
		return NULL;
	return new GPIOControllerLinux(chip, gpiod_chip_name(chip));
}

void Tdl::GPIOControllerLinux::put()
{
	/* XX We really need some kind of assert... */
	if (m_use < 1)
		return;

	if (--m_use == 0) {
		s_controllers.remove(this);

		/* With libgpiod 1.4 and earlier, we don't have refs, so we close
		 * the chip if we opened it ourselves
		 */
#if TDL_GPIO_LINUX_HAS_REF
		gpiod_chip_unref(m_chip);
#else
		if (m_chip_ours)
			gpiod_chip_close(m_chip);
#endif
		delete this;
	}
}

shared_ptr<GPIOControllerLinux::PinWrapper>
Tdl::GPIOControllerLinux::__get_gpio(struct gpiod_line *line,
				     GPIOControllerLinux * ctrl,
				     const struct gpiod_line_request_config * config,
				     bool out_val)
{
	const struct gpiod_line_request_config def_conf = {
		.consumer = "tdl",
		.request_type = GPIOD_LINE_REQUEST_DIRECTION_AS_IS,
		.flags = 0
	};
	if (config == nullptr)
		config = &def_conf;
	int rc = gpiod_line_request(line, config, out_val);
	if (rc != 0) {
		put();
		return shared_ptr<PinWrapper>();
	}
	return make_shared<PinWrapper>(ctrl, line);
}

shared_ptr<GPIOControllerLinux::PinWrapper>
GPIOControllerLinux::get_gpio(const char *name,
			      const char *controller,
			      const struct gpiod_line_request_config * config,
			      bool out_val)
{
	GPIOControllerLinux * ctrl = get_controller(controller);
	if (!ctrl)
		return shared_ptr<PinWrapper>();
	struct gpiod_line * line = gpiod_chip_find_line(ctrl->m_chip, name);
	if (!line) {
		ctrl->put();
		return shared_ptr<PinWrapper>();
	}
	return ctrl->__get_gpio(line, ctrl, config, out_val);
}

shared_ptr<GPIOControllerLinux::PinWrapper>
GPIOControllerLinux::get_gpio(unsigned int index,
			      const char *controller,
			      const struct gpiod_line_request_config * config,
			      bool out_val)
{
	GPIOControllerLinux * ctrl = get_controller(controller);
	if (!ctrl)
		return shared_ptr<PinWrapper>();
	struct gpiod_line * line = gpiod_chip_get_line(ctrl->m_chip, index);
	if (!line) {
		ctrl->put();
		return shared_ptr<PinWrapper>();
	}
	return ctrl->__get_gpio(line, ctrl, config, out_val);
}

shared_ptr<GPIOControllerLinux::PinWrapper>
GPIOControllerLinux::get_gpio(struct gpiod_line *line)
{
	return make_shared<PinWrapper>(nullptr, line);
}


void Tdl::__GPIOPinLinux::set_dir(gpio_dir_t dir, bool out_val) const
{
#if TDL_GPIO_LINUX_HAS_CONFIG
	gpiod_line_set_config(m_pin->m_gpio,
			      dir == gpio_output ?
			      GPIOD_LINE_REQUEST_DIRECTION_OUTPUT :
			      GPIOD_LINE_REQUEST_DIRECTION_INPUT,
			      out_val);
#else
	gpiod_line_release(m_pin->m_gpio);
	const struct gpiod_line_request_config conf = {
		.consumer = "tdl",
		.request_type = dir == gpio_output ?
			GPIOD_LINE_REQUEST_DIRECTION_OUTPUT :
			GPIOD_LINE_REQUEST_DIRECTION_INPUT,
		.flags = 0
	};
	/* Ignore error, not much we can do about it */
	gpiod_line_request(m_pin->m_gpio, &conf, out_val);
#endif
}
