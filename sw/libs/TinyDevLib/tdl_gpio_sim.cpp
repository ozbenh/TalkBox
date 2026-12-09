/*
 * Simulated GPIOs (tdl_gpio_sim.h): the chip's GPIO bank on the board
 *
 * Each GPIO keeps what the program set (output or not, its value, its
 * pull) in one word, changed by compare-and-swap, from which the pad
 * pin's state follows. Setting the pin again until the word stays the
 * same makes the last change win even when two threads race.
 */
#include <atomic>
#include <cstdio>

#include "tdl_gpio_sim.h"
#include "tdl_sim_board.h"

using namespace Tdl;
using namespace Tdl::Sim;

namespace {
	enum {
		/* The program's */
		OUTPUT		= 1u << 0,
		VALUE		= 1u << 1,
		PULL_SHIFT	= 2,
		PULL_MASK	= 3u << PULL_SHIFT,
		/* Who has the pad, and the peripheral's drive */
		FUNC_SHIFT	= 4,
		FUNC_MASK	= 3u << FUNC_SHIFT,
		P_OUT		= 1u << 6,
		P_OE		= 1u << 7,
	};

	Pin::State pad_state(uint32_t w)
	{
		bool drive = (w & FUNC_MASK) ? (w & P_OE) : (w & OUTPUT);
		bool value = (w & FUNC_MASK) ? (w & P_OUT) : (w & VALUE);

		if (drive)
			return value ? Pin::DRIVE_HIGH : Pin::DRIVE_LOW;
		switch ((w & PULL_MASK) >> PULL_SHIFT) {
		case gpio_pull_up:	return Pin::PULL_HIGH;
		case gpio_pull_down:	return Pin::PULL_LOW;
		default:		return Pin::HIZ;
		}
	}
}

struct Tdl::Sim::GpioBank {
	struct Gpio {
		Gpio(Board *board, const char *name)
			: net(board, name), pad(&net, name), word(0) { }

		Net			net;
		Pin			pad;
		std::atomic<uint32_t>	word;
	};

	GpioBank(Board *board)
	{
		for (unsigned int i = 0; i < TDL_SIM_GPIO_COUNT; i++) {
			snprintf(names[i], sizeof(names[i]), "GPIO%u", i);
			gpios[i] = new Gpio(board, names[i]);
		}
	}

	~GpioBank()
	{
		for (Gpio *g : gpios)
			delete g;
	}

	/* Change the word: clear, then set, those bits */
	void update(unsigned int gpio, uint32_t clear, uint32_t set)
	{
		Gpio *g = gpios[gpio];
		uint32_t w = g->word.load(std::memory_order_relaxed);

		while (!g->word.compare_exchange_weak(w, (w & ~clear) | set,
						      std::memory_order_acq_rel))
			;
		do {
			w = g->word.load(std::memory_order_acquire);
			g->pad.set(pad_state(w));
		} while (g->word.load(std::memory_order_acquire) != w);
	}

	Gpio *	gpios[TDL_SIM_GPIO_COUNT];
	char	names[TDL_SIM_GPIO_COUNT][8];
};

GpioBank *Tdl::Sim::gpio_bank_create(Board *board)
{
	return new GpioBank(board);
}

void Tdl::Sim::gpio_bank_destroy(GpioBank *bank)
{
	delete bank;
}

static GpioBank *bank()
{
	Board *b = Board::get();

	TDL_ASSERT(b);
	return b->gpios();
}

Net *Tdl::Sim::gpio_net(unsigned int gpio)
{
	if (gpio >= TDL_SIM_GPIO_COUNT)
		return nullptr;
	return &bank()->gpios[gpio]->net;
}

void Tdl::Sim::gpio_set_function(unsigned int gpio, unsigned int func)
{
	TDL_ASSERT(gpio < TDL_SIM_GPIO_COUNT && func <= 3);
	bank()->update(gpio, FUNC_MASK, func << FUNC_SHIFT);
}

unsigned int Tdl::Sim::gpio_function(unsigned int gpio)
{
	TDL_ASSERT(gpio < TDL_SIM_GPIO_COUNT);
	return (bank()->gpios[gpio]->word.load(std::memory_order_acquire) & FUNC_MASK) >> FUNC_SHIFT;
}

void Tdl::Sim::gpio_set_peripheral(unsigned int gpio, bool out, bool oe)
{
	TDL_ASSERT(gpio < TDL_SIM_GPIO_COUNT);
	bank()->update(gpio, P_OUT | P_OE, (out ? P_OUT : 0) | (oe ? P_OE : 0));
}

Tdl::__GPIOPinSim::__GPIOPinSim(unsigned int gpio_no, gpio_dir_t dir, bool out_val)
	: m_gpio(gpio_no < TDL_SIM_GPIO_COUNT ? (int)gpio_no : -1)
{
	if (is_valid())
		set_dir(dir, out_val);
}

void Tdl::__GPIOPinSim::set_dir(gpio_dir_t dir, bool out_val) const
{
	if (dir == gpio_output)
		bank()->update(m_gpio, VALUE, OUTPUT | (out_val ? VALUE : 0));
	else
		bank()->update(m_gpio, OUTPUT, 0);
}

void Tdl::__GPIOPinSim::set_pull(gpio_pull_t pull) const
{
	bank()->update(m_gpio, PULL_MASK, (uint32_t)pull << PULL_SHIFT);
}

void Tdl::__GPIOPinSim::set(bool value) const
{
	bank()->update(m_gpio, VALUE, value ? VALUE : 0);
}

bool Tdl::__GPIOPinSim::get() const
{
	return bank()->gpios[m_gpio]->net.get();
}
