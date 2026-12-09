#ifndef _TDL_PIO_RP2040_H
#define _TDL_PIO_RP2040_H

/*
 * The RP2040's and RP2350's PIO, on the Pico and in the simulator.
 *
 * On the Pico, inline calls to the SDK (hardware/pio.h), so no cost; in
 * the simulator, the emulated blocks of the simulated chip
 * (tdl_rp2040_sim.h, tdl_pio_rp2040_sim.h). Only what the emulator
 * implements: loading a program, configuring, starting, stopping and
 * restarting a state machine, forcing an instruction into it, its FIFOs,
 * its pins, and its interrupt sources.
 *
 * Programs: pioasm's headers, whose instructions and wrap a Program takes
 * (TDL_PIO_PROGRAM()). In the simulator, build them with
 * PICO_NO_HARDWARE set to 1: they then need nothing of the SDK. No
 * side-set nor .origin yet.
 *
 * The pins: give a pad to a block with gpio_init(); its pulls are still
 * set through a GPIOPin (set_pull()).
 *
 * The interrupts: an InterruptPio is one of a block's two lines
 * (set_irq_source() picks what raises it), taken by the core that
 * creates it, like any TDL interrupt (tdl_interrupt.h). One per line.
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_interrupt.h"

#if TDL_PLATFORM == TDL_PLATFORM_RP2040
#include "hardware/clocks.h"
#include "hardware/pio.h"
#else
#include "tdl_pio_rp2040_sim.h"
#endif

namespace Tdl {
	namespace Pio {

#if TDL_PLATFORM == TDL_PLATFORM_RP2040
		typedef PIO			Block;
		typedef pio_sm_config		Config;
#else
		typedef Sim::PioBlock *		Block;
		typedef Sim::PioSmConfig	Config;
#endif

		/* A program: pioasm's instructions, and its wrap */
		struct Program {
			const uint16_t *	instructions;
			uint8_t			length;
			uint8_t			wrap_target;
			uint8_t			wrap;
		};

		/* The Program of pioasm's program name */
#define TDL_PIO_PROGRAM(name) {						\
	name##_program_instructions,					\
	(uint8_t)(sizeof(name##_program_instructions) /			\
		  sizeof(name##_program_instructions[0])),		\
	name##_wrap_target,						\
	name##_wrap,							\
}

		enum Join {
			JOIN_NONE,		/* 4 deep each way */
			JOIN_TX,		/* an 8 deep TX FIFO, no RX */
			JOIN_RX,		/* an 8 deep RX FIFO, no TX */
		};

		/* Interrupt sources (set_irq_source()) */
		static inline constexpr unsigned int src_rx_not_empty(unsigned int sm) { return sm; }
		static inline constexpr unsigned int src_tx_not_full(unsigned int sm) { return 4 + sm; }
		static inline constexpr unsigned int src_irq(unsigned int flag) { return 8 + flag; }

		/*
		 * Instructions, for exec(): their encodings, from the
		 * datasheet
		 */
		enum SetDest { SET_PINS = 0, SET_X = 1, SET_Y = 2, SET_PINDIRS = 4 };
		enum OutDest {
			OUT_PINS = 0, OUT_X = 1, OUT_Y = 2, OUT_NULL = 3,
			OUT_PINDIRS = 4, OUT_PC = 5, OUT_ISR = 6, OUT_EXEC = 7,
		};
		enum MovDest {
			MOV_PINS = 0, MOV_X = 1, MOV_Y = 2, MOV_EXEC = 4,
			MOV_PC = 5, MOV_ISR = 6, MOV_OSR = 7,
		};
		enum MovSrc {
			MOVS_PINS = 0, MOVS_X = 1, MOVS_Y = 2, MOVS_NULL = 3,
			MOVS_STATUS = 5, MOVS_ISR = 6, MOVS_OSR = 7,
		};

		static inline constexpr uint16_t encode_jmp(unsigned int addr)
			{ return (uint16_t)(addr & 0x1f); }
		static inline constexpr uint16_t encode_set(SetDest dest, unsigned int value)
			{ return (uint16_t)(0xe000 | dest << 5 | (value & 0x1f)); }
		static inline constexpr uint16_t encode_out(OutDest dest, unsigned int bits)
			{ return (uint16_t)(0x6000 | dest << 5 | (bits & 0x1f)); }
		static inline constexpr uint16_t encode_mov(MovDest dest, MovSrc src)
			{ return (uint16_t)(0xa000 | dest << 5 | src); }
		static inline constexpr uint16_t encode_mov_not(MovDest dest, MovSrc src)
			{ return (uint16_t)(0xa000 | dest << 5 | 1 << 3 | src); }

#if TDL_PLATFORM == TDL_PLATFORM_RP2040
		static inline Block block(unsigned int n)	{ return pio_get_instance(n); }
		static inline uint32_t sys_clk_hz()		{ return clock_get_hz(clk_sys); }

		/* Where it was loaded */
		static inline int add_program(Block b, const Program *p)
		{
			pio_program_t prog = {};

			prog.instructions = p->instructions;
			prog.length = p->length;
			prog.origin = -1;
			return pio_add_program(b, &prog);
		}

		/* The SDK's defaults, and the program's wrap */
		static inline Config default_config(const Program *p, unsigned int offset)
		{
			Config c = pio_get_default_sm_config();

			sm_config_set_wrap(&c, offset + p->wrap_target, offset + p->wrap);
			return c;
		}

		static inline void config_in_pins(Config *c, unsigned int base)
			{ sm_config_set_in_pins(c, base); }
		static inline void config_jmp_pin(Config *c, unsigned int pin)
			{ sm_config_set_jmp_pin(c, pin); }
		static inline void config_set_pins(Config *c, unsigned int base, unsigned int count)
			{ sm_config_set_set_pins(c, base, count); }
		static inline void config_out_pins(Config *c, unsigned int base, unsigned int count)
			{ sm_config_set_out_pins(c, base, count); }
		static inline void config_clkdiv(Config *c, float div)
			{ sm_config_set_clkdiv(c, div); }
		static inline void config_in_shift(Config *c, bool right, bool autopush,
						   unsigned int threshold)
			{ sm_config_set_in_shift(c, right, autopush, threshold); }
		static inline void config_out_shift(Config *c, bool right, bool autopull,
						    unsigned int threshold)
			{ sm_config_set_out_shift(c, right, autopull, threshold); }
		static inline void config_fifo_join(Config *c, Join join)
		{
			sm_config_set_fifo_join(c, join == JOIN_TX ? PIO_FIFO_JOIN_TX :
					       join == JOIN_RX ? PIO_FIFO_JOIN_RX :
					       PIO_FIFO_JOIN_NONE);
		}

		/* -1 if none is left and not required */
		static inline int claim_sm(Block b, bool required)
			{ return pio_claim_unused_sm(b, required); }
		static inline void gpio_init(Block b, unsigned int pin)
			{ pio_gpio_init(b, pin); }
		/* Give the pad back to the program, as an input */
		static inline void gpio_release(Block b, unsigned int pin)
			{ ::gpio_init(pin); }
		static inline void sm_set_pindirs(Block b, unsigned int sm, unsigned int base,
						  unsigned int count, bool out)
			{ pio_sm_set_consecutive_pindirs(b, sm, base, count, out); }
		static inline void sm_init(Block b, unsigned int sm, unsigned int pc, const Config *c)
			{ pio_sm_init(b, sm, pc, c); }
		static inline void sm_set_enabled(Block b, unsigned int sm, bool enabled)
			{ pio_sm_set_enabled(b, sm, enabled); }
		static inline void sm_restart(Block b, unsigned int sm)
			{ pio_sm_restart(b, sm); }
		static inline void sm_exec(Block b, unsigned int sm, uint16_t instr)
			{ pio_sm_exec(b, sm, instr); }

		static inline bool sm_rx_empty(Block b, unsigned int sm)
			{ return pio_sm_is_rx_fifo_empty(b, sm); }
		static inline unsigned int sm_rx_level(Block b, unsigned int sm)
			{ return pio_sm_get_rx_fifo_level(b, sm); }
		static inline bool sm_tx_full(Block b, unsigned int sm)
			{ return pio_sm_is_tx_fifo_full(b, sm); }
		/* An empty FIFO reads as 0 */
		static inline uint32_t sm_get(Block b, unsigned int sm)
			{ return pio_sm_get(b, sm); }
		/* Lost if the FIFO is full */
		static inline void sm_put(Block b, unsigned int sm, uint32_t data)
			{ pio_sm_put(b, sm, data); }
		static inline void sm_clear_fifos(Block b, unsigned int sm)
			{ pio_sm_clear_fifos(b, sm); }

		/* Source (src_*()) raising line (0 or 1), or not */
		static inline void set_irq_source(Block b, unsigned int line, unsigned int source,
						  bool enabled)
		{
			if (line)
				pio_set_irq1_source_enabled(b, (pio_interrupt_source_t)source, enabled);
			else
				pio_set_irq0_source_enabled(b, (pio_interrupt_source_t)source, enabled);
		}

		/* Set or clear one of the block's IRQ flags (0-7) from the CPU, for a state
		 * machine waiting on it
		 */
		static inline void irq_force(Block b, unsigned int flag)
			{ b->irq_force = 1u << flag; }
		static inline void irq_clear(Block b, unsigned int flag)
			{ pio_interrupt_clear(b, flag); }
#else
		Block		block(unsigned int n);
		uint32_t	sys_clk_hz();
		int		add_program(Block b, const Program *p);
		Config		default_config(const Program *p, unsigned int offset);
		void		config_in_pins(Config *c, unsigned int base);
		void		config_jmp_pin(Config *c, unsigned int pin);
		void		config_set_pins(Config *c, unsigned int base, unsigned int count);
		void		config_out_pins(Config *c, unsigned int base, unsigned int count);
		void		config_clkdiv(Config *c, float div);
		void		config_in_shift(Config *c, bool right, bool autopush,
						unsigned int threshold);
		void		config_out_shift(Config *c, bool right, bool autopull,
						 unsigned int threshold);
		void		config_fifo_join(Config *c, Join join);
		int		claim_sm(Block b, bool required);
		void		gpio_init(Block b, unsigned int pin);
		void		gpio_release(Block b, unsigned int pin);
		void		sm_set_pindirs(Block b, unsigned int sm, unsigned int base,
					       unsigned int count, bool out);
		void		sm_init(Block b, unsigned int sm, unsigned int pc, const Config *c);
		void		sm_set_enabled(Block b, unsigned int sm, bool enabled);
		void		sm_restart(Block b, unsigned int sm);
		void		sm_exec(Block b, unsigned int sm, uint16_t instr);
		bool		sm_rx_empty(Block b, unsigned int sm);
		unsigned int	sm_rx_level(Block b, unsigned int sm);
		bool		sm_tx_full(Block b, unsigned int sm);
		uint32_t	sm_get(Block b, unsigned int sm);
		void		sm_put(Block b, unsigned int sm, uint32_t data);
		void		sm_clear_fifos(Block b, unsigned int sm);
		void		set_irq_source(Block b, unsigned int line, unsigned int source,
					       bool enabled);
		void		irq_force(Block b, unsigned int flag);
		void		irq_clear(Block b, unsigned int flag);
#endif
	};

	class InterruptPio : public Interrupt {
	public:
		InterruptPio(Pio::Block block, unsigned int line);
		~InterruptPio();

	protected:
		virtual void	hw_enable(bool on);
		virtual void	hw_set_priority(unsigned int level);

	private:
		unsigned int	m_block;
		unsigned int	m_line;
	};
};

#endif /* _TDL_PIO_RP2040_H */
