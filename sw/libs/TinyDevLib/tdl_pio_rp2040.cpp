/*
 * PIO interrupts on the Pico (tdl_pio_rp2040.h): an exclusive handler on
 * each line in use, which calls its InterruptPio
 */
#include "hardware/irq.h"

#include "tdl_pio_rp2040.h"

using namespace Tdl;

namespace {
	InterruptPio *	s_irqs[3][2];

	template <unsigned int B, unsigned int L>
	void handler(void)
	{
		s_irqs[B][L]->fire();
	}

	/* One handler a line: the SDK gives a handler no context */
	const irq_handler_t HANDLERS[3][2] = {
		{ handler<0, 0>, handler<0, 1> },
		{ handler<1, 0>, handler<1, 1> },
		{ handler<2, 0>, handler<2, 1> },
	};
}

Tdl::InterruptPio::InterruptPio(Pio::Block pio, unsigned int line)
	: m_block(pio_get_index(pio)), m_line(line)
{
	TDL_ASSERT(m_block < NUM_PIOS && line < 2 && !s_irqs[m_block][line]);
	s_irqs[m_block][line] = this;
	irq_set_exclusive_handler(pio_get_irq_num(pio, line), HANDLERS[m_block][line]);
}

Tdl::InterruptPio::~InterruptPio()
{
	shutdown();
	irq_remove_handler(pio_get_irq_num(pio_get_instance(m_block), m_line),
			   HANDLERS[m_block][m_line]);
	s_irqs[m_block][m_line] = nullptr;
}

void Tdl::InterruptPio::hw_enable(bool on)
{
	irq_set_enabled(pio_get_irq_num(pio_get_instance(m_block), m_line), on);
}

void Tdl::InterruptPio::hw_set_priority(unsigned int level)
{
	irq_set_priority(pio_get_irq_num(pio_get_instance(m_block), m_line),
			 nvic_priority(level));
}
