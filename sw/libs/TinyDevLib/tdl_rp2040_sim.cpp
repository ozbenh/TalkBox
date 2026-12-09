/*
 * A simulated RP2040 or RP2350 (tdl_rp2040_sim.h)
 */
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "tdl_rp2040_sim.h"
#include "tdl_gpio_sim.h"

#define RP2040_SYS_CLK_HZ	125000000u
#define RP2350_SYS_CLK_HZ	150000000u

using namespace Tdl;
using namespace Tdl::Sim;

namespace {
	std::atomic<Rp2040 *> s_chip;

	uint32_t default_clk(Rp2040::Model model)
	{
		return model == Rp2040::RP2040 ? RP2040_SYS_CLK_HZ : RP2350_SYS_CLK_HZ;
	}
}

/* A pad's input synchronizer: two flops on the system clock, the second
 * driving the synchronized net. Woken by the pad, it runs until the flops
 * have caught up with it.
 */
struct Tdl::Sim::Rp2040::Sync : public Clocked {
	Sync(Rp2040 *chip, unsigned int gpio)
		: Clocked(chip->sysclk()),
		  in(gpio_net(gpio), gpio_net(gpio)->name(), Pin::HIZ, this, true),
		  f1(gpio_net(gpio)->get()), f2(f1),
		  out(chip->m_synced[gpio], chip->m_names[gpio], level(f2)) { }

	static Pin::State level(bool v)	{ return v ? Pin::DRIVE_HIGH : Pin::DRIVE_LOW; }

	virtual void clock(uint64_t edge)
	{
		f2 = f1;
		f1 = in.high();
		out.set(level(f2));
		set_countdown(f2 != f1 ? 1 : 0);
	}

	/* The pad and the input stage, then the flops: built in this order */
	Pin	in;
	bool	f1, f2;
	Pin	out;
};

Tdl::Sim::Rp2040::Rp2040(Board *board, Model model, uint32_t sys_clk_hz)
	: m_board(board), m_model(model),
	  m_sys_clk_hz(sys_clk_hz ? sys_clk_hz : default_clk(model)),
	  m_clk(nullptr), m_synced(), m_syncs(), m_pios()
{
	Rp2040 *none = nullptr;

	if (!s_chip.compare_exchange_strong(none, this)) {
		fprintf(stderr, "[sim] a second chip can't be created\n");
		abort();
	}
	m_clk = new Clk(board, m_sys_clk_hz);
	for (unsigned int i = 0; i < GPIOS; i++) {
		snprintf(m_names[i], sizeof(m_names[i]), "GPIO%u.sync", i);
		m_synced[i] = new Net(board, m_names[i]);
		m_syncs[i] = new Sync(this, i);
	}
	for (unsigned int i = 0; i < MAX_PIOS; i++)
		m_pios[i] = new PioBlock(this, i);
}

Tdl::Sim::Rp2040::~Rp2040()
{
	for (PioBlock *p : m_pios)
		delete p;
	for (unsigned int i = 0; i < GPIOS; i++) {
		delete m_syncs[i];
		delete m_synced[i];
	}
	delete m_clk;
	s_chip.store(nullptr);
}

Rp2040 *Tdl::Sim::Rp2040::get()
{
	return s_chip.load(std::memory_order_acquire);
}

const char *Tdl::Sim::Rp2040::name() const
{
	return m_model == RP2040 ? "RP2040" : "RP2350";
}

PioBlock *Tdl::Sim::Rp2040::pio(unsigned int n)
{
	TDL_ASSERT(n < pio_count());
	return m_pios[n];
}

/* As the board last resolved it: from a clocked object, the previous
 * instants'
 */
bool Tdl::Sim::Rp2040::read(unsigned int pin) const
{
	return pin < GPIOS ? m_synced[pin]->level() == Net::HIGH : false;
}

time_ps_t Tdl::Sim::Rp2040::cycle_time(uint64_t cycle) const
{
	return m_clk->edge_time(cycle);
}

uint64_t Tdl::Sim::Rp2040::cycle_at(time_ps_t t) const
{
	return t ? m_clk->edge_after(t - 1) : 0;
}
