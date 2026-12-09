/*
 * Timers on the Pico (tdl_timer.h): one hardware alarm each
 */
#include "hardware/irq.h"
#include "hardware/timer.h"

#include "tdl_timer.h"

using namespace Tdl;

namespace {
	TimerBase *	s_timers[NUM_GENERIC_TIMERS * NUM_ALARMS];
}

struct Tdl::TimerIrq {
	static void	alarm(uint alarm_num)
	{
		TimerBase *t = s_timers[alarm_num];

		if (t && t->enabled())
			t->due();
	}
};

uint64_t Tdl::timer_now_us()
{
	return time_us_64();
}

Tdl::TimerBase::TimerBase()
	: m_alarm(hardware_alarm_claim_unused(true))
{
	s_timers[m_alarm] = this;
	/* Enables the interrupt on the calling core */
	hardware_alarm_set_callback(m_alarm, TimerIrq::alarm);
	enable();
}

Tdl::TimerBase::~TimerBase()
{
	shutdown();
	hardware_alarm_set_callback(m_alarm, nullptr);
	s_timers[m_alarm] = nullptr;
	hardware_alarm_unclaim(m_alarm);
}

void Tdl::TimerBase::hw_enable(bool on)
{
	irq_set_enabled(hardware_alarm_get_irq_num(m_alarm), on);
}

void Tdl::TimerBase::hw_set_priority(unsigned int level)
{
	irq_set_priority(hardware_alarm_get_irq_num(m_alarm), nvic_priority(level));
}

void Tdl::TimerBase::arm(uint64_t at)
{
	/* The SDK doesn't arm a time already past (nor fire it): aim just
	 * ahead of now instead, until it takes
	 */
	while (hardware_alarm_set_target(m_alarm, from_us_since_boot(at)))
		at = time_us_64() + 1;
}

void Tdl::TimerBase::disarm()
{
	hardware_alarm_cancel(m_alarm);
}
