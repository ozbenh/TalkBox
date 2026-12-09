/*
 * The base of the ADB devices (adb_device.h)
 */
#include <cstring>

#include "tdl_common.h"
#include "tdl_core.h"

#include "adb_device.h"

namespace Adb {

	/* The device's reset bit, above the 16 ready bits */
	#define RESET_BIT(index)	(16 + (index))

	/* m_pending's bit for a handler change, above the bits of registers 0 to 2 */
	#define PENDING_HANDLER		0x08

	Device::Device(const char *name, unsigned int address, const uint8_t *handlers)
		: m_name(name), m_default_address(address), m_handlers(handlers), m_index(0),
		  m_bits(nullptr), m_r0(), m_regs(), m_writes(), m_pending(0), m_address(address),
		  m_handler(handlers[0]), m_srq_enabled(true), m_collided(false)
	{
		TDL_ASSERT(handlers[0]);
	}

	Device::DevEvent Device::check_event(unsigned int *reg, uint8_t *buf, unsigned int *len)
	{
		TDL_ASSERT(m_bits);
		DevEvent ev = DevEvent_None;

		if (m_bits->read_bit(RESET_BIT(m_index), std::memory_order_relaxed) &&
		    m_bits->test_and_clear_bit(RESET_BIT(m_index), std::memory_order_acquire))
			return DevEvent_Reset;

		/* Most polls find nothing, so check before masking interrupts */
		if (!m_pending)
			return DevEvent_None;

		Tdl::Core::irq_state_t irqs = Tdl::Core::mask();
		/* Read it again, as a reset may have cleared it since */
		uint8_t pending = m_pending;
		if (pending & PENDING_HANDLER) {
			m_pending = pending & ~PENDING_HANDLER;
			ev = DevEvent_HandlerChange;
		} else if (pending) {
			unsigned int r = __builtin_ctz(pending);
			*reg = r;
			*len = m_writes[r].len;
			memcpy(buf, m_writes[r].data, *len);
			m_pending = pending & ~(1u << r);
			ev = DevEvent_RegWrite;
		}
		Tdl::Core::unmask(irqs);
		return ev;
	}

	/* Acquire: the engine is done reading the stage once it clears the bit */
	bool Device::r0_free() const
	{
		TDL_ASSERT(m_bits);
		return !m_bits->read_bit(m_index, std::memory_order_acquire);
	}

	/* Copy the stage first, then set the ready bit with release, unless the reset bit is
	 * set. Do both in one step, so that a reset coming meanwhile is never followed by an
	 * R0 meant for before it.
	 */
	bool Device::post_r0(const uint8_t *data, unsigned int len)
	{
		TDL_ASSERT(len >= 2 && len <= MAX_LEN && r0_free());
		memcpy(m_r0.data, data, len);
		m_r0.len = len;

		uint32_t v = m_bits->load();
		while (!(v & (1u << RESET_BIT(m_index)))) {
			if (m_bits->compare_exchange(v, v | 1u << m_index,
						     std::memory_order_release))
				return true;
			v = m_bits->load();
		}
		return false;
	}

	void Device::set_reg(unsigned int reg, const uint8_t *data, unsigned int len)
	{
		TDL_ASSERT((reg == 1 || reg == 2) && (!len || (len >= 2 && len <= MAX_LEN)));
		Reg *r = &m_regs[reg - 1];

		Tdl::Core::irq_state_t irqs = Tdl::Core::mask();
		memcpy(r->data, data, len);
		r->len = len;
		Tdl::Core::unmask(irqs);
	}

	/* The poller is the only writer, so it reads without masking interrupts */
	unsigned int Device::get_reg(unsigned int reg, uint8_t *buf) const
	{
		TDL_ASSERT(reg == 1 || reg == 2);
		const Reg *r = &m_regs[reg - 1];

		memcpy(buf, r->data, r->len);
		return r->len;
	}

	bool Device::accepts(unsigned int handler) const
	{
		for (const uint8_t *h = m_handlers; *h; h++)
			if (*h == handler)
				return true;
		return false;
	}

	void Device::write_reg_irq(unsigned int reg, const uint8_t *data, unsigned int len)
	{
		TDL_ASSERT(reg < 3 && len <= MAX_LEN);
		memcpy(m_writes[reg].data, data, len);
		m_writes[reg].len = len;
		m_pending |= 1u << reg;
	}

	void Device::change_handler_irq(unsigned int handler)
	{
		if (!accepts(handler) || handler == m_handler)
			return;
		m_handler = handler;
		m_pending |= PENDING_HANDLER;
	}

	/* The engine calls it at a reset. Put the defaults back, and drop the writes and the
	 * handler change not reported yet.
	 */
	void Device::reset_state()
	{
		m_address = m_default_address;
		m_handler = m_handlers[0];
		m_srq_enabled = true;
		m_collided = false;
		m_pending = 0;
	}

};
