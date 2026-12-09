/*
 * Timers (tdl_timer.h) on a hardware alarm: the Pico's. The hardware may
 * call due() for nothing (an interrupt from before a cancel() or a
 * re-arm): each checks its own time.
 */
#include "tdl_timer.h"

#if TDL_PLATFORM == TDL_PLATFORM_RP2040

using namespace Tdl;

Tdl::OneShotTimer::OneShotTimer()
	: m_deadline(0), m_armed(false)
{
}

Tdl::OneShotTimer::~OneShotTimer()
{
	/* Sanity: ensure we are disabled so a stray timer doesn't crash */
	cancel();
	disable();
}

void Tdl::OneShotTimer::start(uint64_t deadline_us)
{
	Core::irq_state_t s = Core::mask();

	m_deadline = deadline_us;
	m_armed = true;
	arm(deadline_us);
	Core::unmask(s);
}

void Tdl::OneShotTimer::cancel()
{
	Core::irq_state_t s = Core::mask();

	m_armed = false;
	disarm();
	Core::unmask(s);
}

bool Tdl::OneShotTimer::armed() const
{
	return m_armed;
}

void Tdl::OneShotTimer::due()
{
	if (!m_armed)
		return;
	if (timer_now_us() < m_deadline) {
		arm(m_deadline);
		return;
	}
	m_armed = false;
	fire();
}

Tdl::RepeatingTimer::RepeatingTimer()
	: m_period(0), m_next(0), m_armed(false)
{
}

Tdl::RepeatingTimer::~RepeatingTimer()
{
	/* Sanity: ensure we are disabled so a stray timer doesn't crash */
	cancel();
	disable();
}

void Tdl::RepeatingTimer::start(uint64_t period_us)
{
	TDL_ASSERT(period_us);
	Core::irq_state_t s = Core::mask();

	m_period = period_us;
	m_next = timer_now_us() + period_us;
	m_armed = true;
	arm(m_next);
	Core::unmask(s);
}

void Tdl::RepeatingTimer::cancel()
{
	Core::irq_state_t s = Core::mask();

	m_armed = false;
	disarm();
	Core::unmask(s);
}

bool Tdl::RepeatingTimer::armed() const
{
	return m_armed;
}

void Tdl::RepeatingTimer::due()
{
	if (!m_armed)
		return;
	uint64_t now = timer_now_us();
	if (now < m_next) {
		arm(m_next);
		return;
	}
	/* Periods missed altogether are skipped, not caught up */
	do
		m_next += m_period;
	while (m_next <= now);
	arm(m_next);
	fire();
}

#endif
