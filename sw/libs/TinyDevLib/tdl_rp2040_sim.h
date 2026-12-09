#ifndef _TDL_RP2040_SIM_H
#define _TDL_RP2040_SIM_H

/*
 * A simulated RP2040 (Pico 1) or RP2350 (Pico 2), on the board
 * (tdl_sim_board.h): what the simulation needs of it.
 *
 *			RP2040		RP2350
 *	System clock	125 MHz		150 MHz		(the SDK's defaults)
 *	PIO blocks	2		3
 *	PIO version	0		1
 *	GPIOs		30		30 (the RP2350A of the Pico 2)
 *
 * The system clock can be given instead, if the firmware changes it.
 *
 * Its system clock is a clock of the board (Sim::Clk, sysclk()), whose
 * edges the PIO and the pads' input synchronizers are clocked on.
 *
 * Its pads are the board's GPIO nets (tdl_gpio_sim.h). The chip reads
 * them through its input synchronizer, two flops on the system clock, a
 * clocked object per pad with its output on a net of its own (read()):
 * a change is seen from the first system clock edge after it, plus 2
 * cycles. A change exactly on an edge counts as after it: a pad the PIO
 * drives changes on an edge, and a state machine then sees its own output
 * 4 cycles after writing it, as the datasheet says. A synchronizer whose
 * flops have caught up with its pad stops until the pad changes.
 *
 * Its random numbers are TDL's (rand32(), seeded so that a run is the
 * same every time), its timer's alarms TDL's timers (tdl_timer.h), its
 * interrupts TDL's (tdl_interrupt.h). The firmware reaches its PIO
 * through tdl_pio_rp2040.h.
 *
 * One chip: get() is the one created, as for the board, which must exist
 * first.
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_sim_board.h"
#include "tdl_pio_rp2040_sim.h"

namespace Tdl {
	namespace Sim {

		class Rp2040 {
		public:
			enum Model {
				RP2040,
				RP2350,
			};

			static const unsigned int MAX_PIOS = 3;
			static const unsigned int GPIOS = 30;

			/* sys_clk_hz: 0 for the model's default */
			Rp2040(Board *board, Model model, uint32_t sys_clk_hz = 0);
			~Rp2040();

			Rp2040(const Rp2040 &) = delete;
			Rp2040 & operator = (const Rp2040 &) = delete;

			/* The chip, nullptr until it is created */
			static Rp2040 *	get();

			inline Board *	board() const		{ return m_board; }
			inline Scheduler *sim() const		{ return m_board->scheduler(); }
			inline Model	model() const		{ return m_model; }
			const char *	name() const;
			inline uint32_t	sys_clk_hz() const	{ return m_sys_clk_hz; }
			inline unsigned int pio_count() const	{ return m_model == RP2040 ? 2 : 3; }
			inline unsigned int pio_version() const	{ return m_model == RP2040 ? 0 : 1; }

			PioBlock *	pio(unsigned int n);
			inline Clk *	sysclk() const		{ return m_clk; }

			/* A pad as the chip reads it, through its input
			 * synchronizer. 0 for a pin it doesn't have.
			 */
			bool		read(unsigned int pin) const;

			/* The random numbers (rand32()) */
			inline void	seed_rand(uint64_t seed)	{ Sim::seed_rand(seed); }

			/* System clock cycles, the system clock's edges,
			 * counted from simulated time 0: when cycle starts,
			 * and the first cycle that starts at t or after
			 */
			time_ps_t	cycle_time(uint64_t cycle) const;
			uint64_t	cycle_at(time_ps_t t) const;

		private:
			/* A pad's input synchronizer */
			struct Sync;

			Board *		m_board;
			Model		m_model;
			uint32_t	m_sys_clk_hz;
			Clk *		m_clk;
			/* What the synchronizers give, per pad */
			Net *		m_synced[GPIOS];
			Sync *		m_syncs[GPIOS];
			char		m_names[GPIOS][16];
			PioBlock *	m_pios[MAX_PIOS];
		};
	};
};

#endif /* _TDL_RP2040_SIM_H */
