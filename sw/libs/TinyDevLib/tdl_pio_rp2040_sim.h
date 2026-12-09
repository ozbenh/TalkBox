#ifndef _TDL_PIO_RP2040_SIM_H
#define _TDL_PIO_RP2040_SIM_H

/*
 * One emulated PIO block, in simulated time: 32 instruction slots, four
 * state machines, their FIFOs, the IRQ flags, and the block's output
 * and output enable latches for the pads given to it.
 *
 * Each enabled state machine runs one cycle per clock enable of its
 * divider (integer and 1/256 parts, on the system clock): a clocked
 * object on the chip's system clock (Sim::Clocked), clocked on those
 * edges only.
 *
 * The block's latches reach the pads one system cycle after they are
 * written (the register stage between the state machines and the pins).
 * A side-set takes precedence over an OUT or SET to the same pins in the
 * same cycle. Autopull refills an empty OSR on any cycle but an OUT's;
 * an OUT that finds it empty refills it and stalls, and runs on the next
 * cycle.
 *
 * Instructions: all of PIO version 0 (RP2040), with side-set, delays,
 * EXEC (OUT and MOV), autopush and autopull, and MOV STATUS on a FIFO's
 * level. On a version 1 block (RP2350) the encodings version 1 added are
 * not implemented yet; on a version 0 block they are reserved. Either
 * stops the simulation with a message, as does any reserved encoding.
 *
 * The block's two interrupt lines to the CPU are level triggered: each is
 * the OR of its enabled sources, the raw state of which is: each state
 * machine's RX FIFO not empty (bits 0-3), its TX FIFO not full (4-7), and
 * IRQ flags 0-3 (8-11). A line that is up raises the InterruptPio on it
 * (tdl_pio_rp2040.h), and again after each handler while it stays up.
 *
 * Its state machines, and the register stage to the pads, are clocked
 * objects on the board; the CPU's side (Tdl::Pio, tdl_pio_rp2040.h)
 * takes the block's spinlock, as its board side does, so that the cores
 * and the board can reach it at once.
 *
 * The CPU can force an instruction into a state machine (exec()): it
 * runs at once, enabled or not, whatever the clock divider and a delay in
 * progress, and its own delay is ignored, as the datasheet says. The
 * program then goes on from its pc on its next cycle, unless it was a
 * jump; if the state machine had a cycle on the same system cycle, the
 * forced instruction took it (measured on an RP2350). One that stalls is kept, and runs again on the state machine's
 * cycles, in place of the program's, until it completes; another forced
 * instruction replaces it.
 *
 * Simplifications:
 * - The state machines of a block that run on the same system cycle run
 *   one after the other, not all at once: two writing the same pin on
 *   the same cycle may not give the hardware's priority.
 * - An IRQ flag set or cleared is seen at once by the others.
 * - Not emulated: OUT_STICKY and INLINE_OUT_EN, GPIOBASE, IN_COUNT,
 *   the FIFO debug flags, the CPU writing the IRQ flags.
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_sim_board.h"
#include "tdl_spinlock.h"

namespace Tdl {
	class InterruptPio;

	namespace Sim {

		class Rp2040;

		/* A state machine's configuration, what the SDK's pio_sm_config sets */
		struct PioSmConfig {
			uint32_t	clkdiv_int;	/* 1 to 65536 */
			uint8_t		clkdiv_frac;	/* 1/256ths */

			uint8_t		wrap_target;	/* wrap to here... */
			uint8_t		wrap;		/* ...after this */

			uint8_t		sideset_count;	/* bits, the enable bit included */
			bool		sideset_opt;	/* the top side-set bit enables it */
			bool		sideset_pindirs; /* side-set pin directions, not values */
			uint8_t		sideset_base;

			uint8_t		jmp_pin;
			uint8_t		in_base;
			uint8_t		out_base;
			uint8_t		out_count;
			uint8_t		set_base;
			uint8_t		set_count;

			bool		in_shift_right;
			bool		autopush;
			uint8_t		push_threshold;	/* 1 to 32 */
			bool		out_shift_right;
			bool		autopull;
			uint8_t		pull_threshold;	/* 1 to 32 */

			enum {
				JOIN_NONE,
				JOIN_TX,		/* an 8 deep TX FIFO, no RX */
				JOIN_RX,		/* an 8 deep RX FIFO, no TX */
			}		fifo_join;

			/* MOV x, STATUS: all ones when that FIFO's level is below status_n */
			enum {
				STATUS_TX,
				STATUS_RX,
			}		status_sel;
			uint8_t		status_n;
		};

		class PioBlock {
			friend class Tdl::InterruptPio;

		public:
			static const unsigned int SM_COUNT = 4;
			static const unsigned int MEM_SIZE = 32;
			static const unsigned int FIFO_DEPTH = 4;

			PioBlock(Rp2040 *chip, unsigned int index);
			~PioBlock();

			/* Taken by the CPU's side around each call, and by the block's
			 * own side
			 */
			inline Spinlock *lock()			{ return &m_lock; }

			inline unsigned int index() const	{ return m_index; }

			/* The SDK's defaults (pio_get_default_sm_config()) */
			static PioSmConfig default_config();

			/* Load a program as the SDK does: at origin if it is 0 or more,
			 * else in the highest free slots, with its JMPs moved there. The
			 * offset, or -1 if there is no room.
			 */
			int		add_program(const uint16_t *instr, unsigned int length,
						    int origin);

			/* A state machine nobody has claimed, -1 if none is left */
			int		claim_sm();

			/* As pio_sm_init(): stop it, configure it, empty its FIFOs, reset
			 * its counters, and start it at pc when enabled.
			 */
			void		sm_init(unsigned int sm, unsigned int pc,
						const PioSmConfig *config);
			void		sm_set_enabled(unsigned int sm, bool enabled);
			/* As pio_sm_restart(): clears the shift counters, the ISR, the
			 * delay, the IRQ wait and a forced instruction still pending
			 */
			void		sm_restart(unsigned int sm);
			/* Runs instr in the state machine (pio_sm_exec()) */
			void		sm_exec(unsigned int sm, uint16_t instr);
			/* Directions of count pins from base */
			void		sm_set_pindirs(unsigned int sm, unsigned int base,
						       unsigned int count, bool out);

			/* The FIFOs, the CPU's side */
			unsigned int	tx_level(unsigned int sm) const;
			unsigned int	rx_level(unsigned int sm) const;
			bool		tx_full(unsigned int sm) const;
			bool		rx_empty(unsigned int sm) const;
			/* False if the FIFO is full, or empty */
			bool		put(unsigned int sm, uint32_t data);
			bool		get(unsigned int sm, uint32_t *data);
			/* Empties both */
			void		clear_fifos(unsigned int sm);

			/* Enable or disable source (0-11, as above) on interrupt line n */
			void		set_irq_source(unsigned int n, unsigned int source,
						       bool enabled);
			/* Set or clear IRQ flag (0-7) from the CPU (IRQ_FORCE, IRQ) */
			void		irq_force(unsigned int flag);
			void		irq_clear(unsigned int flag);

			/* Give a pad to this block (pio_gpio_init()) */
			void		gpio_init(unsigned int pin);

			/* The interrupt lines' levels, raising their interrupts if up */
			void		update_irq_lines();

		private:
			struct Fifo {
				uint32_t	data[2 * FIFO_DEPTH];
				unsigned int	head;
				unsigned int	count;
				unsigned int	depth;

				void		clear()		{ head = count = 0; }
				bool		full() const	{ return count >= depth; }
				bool		empty() const	{ return count == 0; }
				void		push(uint32_t v);
				uint32_t	pop();
			};

			/* The clocked objects: a state machine's clock enables, and the
			 * register stage
			 */
			struct SmClock;
			struct LatchClock;

			struct Sm {

				PioSmConfig	config;
				bool		enabled;
				unsigned int	pc;
				uint32_t	x, y;
				uint32_t	isr, osr;
				unsigned int	isr_count;	/* bits shifted in */
				unsigned int	osr_count;	/* bits shifted out, 32: empty */
				unsigned int	delay;		/* cycles still to wait */
				bool		irq_waiting;	/* IRQ WAIT: set, now waiting */
				bool		exec_pending;	/* run exec_instr next */
				bool		exec_forced;	/* from exec(): no delay */
				/* The system cycle the last forced instruction ran on */
				uint64_t	forced_cycle;
				uint16_t	exec_instr;
				Fifo		tx, rx;
				/* The divider, in 1/256ths of a system cycle */
				uint64_t	clk_acc;
				SmClock *	clock;
			};

			enum Result {
				DONE,		/* go to the next instruction */
				STALL,		/* run it again next cycle */
				JUMP,		/* go to the pc it set */
				EXEC,		/* OUT or MOV EXEC: run exec_instr next */
			};

			/* Looks at the lines again, after a handler */
			struct IrqModel;

			/* On their edges, on the board's thread */
			void		sm_clock(unsigned int sm, uint64_t edge);
			void		latch_clock();

			void		step(unsigned int sm);
			void		run(unsigned int sm);
			Result		execute(unsigned int sm, uint16_t instr);
			[[noreturn]] void bad(unsigned int sm, uint16_t instr, const char *why);
			void		schedule(Sm *s);

			unsigned int	irq_flag(unsigned int sm, uint16_t instr,
						 unsigned int index);
			uint32_t	read_pins();
			uint32_t	in_pins(const Sm *s);
			void		write_latch(uint32_t *latch, unsigned int base,
						    unsigned int count, uint32_t value);
			void		apply_latches();
			void		restart(Sm *s);
			void		autopull(Sm *s);

			Rp2040 *	m_chip;
			unsigned int	m_index;
			Spinlock	m_lock;
			InterruptPio *	m_irqs[2];
			IrqModel *	m_irq_model;
			uint16_t	m_mem[MEM_SIZE];
			uint32_t	m_used;		/* instruction slots in use */
			unsigned int	m_claimed;	/* state machines */
			uint8_t		m_irq;		/* the 8 IRQ flags */
			/* The interrupt lines to the CPU: enabled sources, and levels */
			uint32_t	m_inte[2];
			bool		m_line[2];
			uint32_t	m_out;		/* output latches, by pin */
			uint32_t	m_oe;		/* output enables, by pin */

			/* The latches on their way to the pads: what they were after each
			 * cycle's writes, and when the pads take it
			 */
			struct Latches {
				time_ps_t	at;
				uint32_t	out;
				uint32_t	oe;
			};
			static const unsigned int LATCH_QUEUE = 4;
			Latches		m_queue[LATCH_QUEUE];
			unsigned int	m_queued;
			LatchClock *	m_latch_clock;
			/* What the pads see */
			uint32_t	m_pad_out;
			uint32_t	m_pad_oe;

			Sm		m_sms[SM_COUNT];
		};

	};
};

#endif /* _TDL_PIO_RP2040_SIM_H */
