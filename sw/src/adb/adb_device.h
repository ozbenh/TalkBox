#ifndef __ADB_DEVICE_H
#define __ADB_DEVICE_H

/*
 * The base of the ADB devices (a keyboard, a mouse) that the engine (adb_engine.h) plays on
 * the line. A device is a poller, and the engine answers every command from the data the
 * base holds:
 * - Talk R0 from the R0 stage, which the poller fills while it is free, then posts;
 * - Talk R1 and R2 from the registers, which the poller sets with set_reg();
 * - Listen R0 to R2 with write_reg_irq(), whose default keeps the data for the poller to
 *   read with check_event();
 * - Listen R3 and the other commands into the engine's state for the device (its address,
 *   handler and SRQ enable), which the poller reads.
 *
 * Each buffer has one writer. The R0 stage belongs to the poller until it posts it, then to
 * the engine until the engine sends it whole or drops it. The engine's shared word says
 * which with a "ready" bit per device. A reset, or a Flush, drops the stage and sets the
 * device's "reset" bit in the same word, and check_event() then reports it.
 *
 * The engine calls write_reg_irq() and change_handler_irq() from the ADB interrupts. A
 * device may override them to act on a write or a handler change at once, for example a
 * device that mustn't miss any of several writes in a row to one register. The rest is for
 * the poller, which must run on the processor that takes the ADB interrupts, as set_reg()
 * and check_event() mask interrupts around their copy.
 */

#include <cstdint>

#include "tdl_common.h"
#include "tdl_poll.h"
#include "tdl_shared_word.h"

namespace Adb {

	class Engine;

	class Device : public Tdl::Poller {
		friend class Engine;

	public:
		/* The most bytes a register holds */
		static const unsigned int MAX_LEN = 8;

		inline const char *name() const		{ return m_name; }

		/* The engine's state for the device, as the Mac set it. Read only, from any
		 * context.
		 */
		inline unsigned int address() const	{ return m_address; }
		inline unsigned int handler() const	{ return m_handler; }
		inline bool	srq_enabled() const	{ return m_srq_enabled; }

	protected:
		/* What check_event() reports */
		enum DevEvent {
			DevEvent_None,
			DevEvent_Reset,		/* a reset or a Flush */
			DevEvent_HandlerChange,	/* the Mac changed the handler */
			DevEvent_RegWrite,	/* the Mac wrote a register with Listen */
		};

		/* Name the device in the engine's logs with name. address is its address after a
		 * reset, which tells its kind (2 a keyboard, 3 a mouse). handlers lists the
		 * handlers it accepts, ended by a 0. The first one is its handler after a reset.
		 */
		Device(const char *name, unsigned int address, const uint8_t *handlers);
		/* A device is never deleted through a pointer to it */
		~Device() { }

		/* Report one event since the last call: the reset first, then a handler change,
		 * then the register writes, the lowest register first. For a write, set *reg (0
		 * to 2), copy the data into buf (MAX_LEN bytes) and set *len. The poller calls it
		 * until it returns DevEvent_None. A reset drops the R0 posted before it, and the
		 * writes the poller hadn't read yet.
		 */
		DevEvent	check_event(unsigned int *reg, uint8_t *buf, unsigned int *len);

		/* Tell whether the R0 stage is the poller's: the R0 posted last has gone out
		 * whole, or the engine dropped it.
		 */
		bool		r0_free() const;

		/* Copy data (2 to 8 bytes) into the R0 stage, which must be free, and hand it to
		 * the engine for the next Talk R0. Return false, and leave the stage free, while
		 * a reset is pending. The poller must first get the reset from check_event().
		 */
		bool		post_r0(const uint8_t *data, unsigned int len);

		/* Set register reg (1 or 2) to data, 2 to 8 bytes, which the engine sends when
		 * the Mac reads it with a Talk. A len of 0 empties the register, and the device
		 * then doesn't answer.
		 */
		void		set_reg(unsigned int reg, const uint8_t *data,
					unsigned int len);

		/* Copy register reg (1 or 2) into buf (MAX_LEN bytes), and return its length */
		unsigned int	get_reg(unsigned int reg, uint8_t *buf) const;

		/* Tell whether the device accepts handler */
		bool		accepts(unsigned int handler) const;

		/* The engine calls it from the ADB interrupts with the data (2 to 8 bytes) of a
		 * Listen to register reg (0 to 2). By default, keep the data for check_event(),
		 * the last write to each register only.
		 */
		virtual void	write_reg_irq(unsigned int reg, const uint8_t *data,
					      unsigned int len);

		/* The engine calls it from the ADB interrupts when a Listen R3 asks for handler.
		 * By default, switch to it if the device accepts it, and report the change with
		 * check_event().
		 */
		virtual void	change_handler_irq(unsigned int handler);

	private:
		struct Reg {
			uint8_t		data[MAX_LEN];
			uint8_t		len;
		};

		/* The engine's */
		void		reset_state();

		const char *	m_name;
		const uint8_t	m_default_address;
		const uint8_t *	m_handlers;

		/* Set by Engine::add(): the device's bits in the engine's shared word (ready at
		 * m_index, reset at 16 + m_index), and the word
		 */
		unsigned int	m_index;
		Tdl::SharedBits	*m_bits;

		/* The R0 stage, owned as the ready bit says */
		Reg		m_r0;
		/* Registers 1 and 2, the poller's */
		Reg		m_regs[2];
		/* The last Listen to registers 0 to 2, which write_reg_irq() keeps */
		Reg		m_writes[3];
		/* What check_event() has to report: a bit per register written, and
		 * PENDING_HANDLER
		 */
		volatile uint8_t m_pending;

		/* The engine's state for the device, written by the engine only */
		volatile uint8_t m_address;
		volatile uint8_t m_handler;
		volatile bool	m_srq_enabled;
		/* Its last Talk R3 reply collided, or another device of ours at its address
		 * answered it
		 */
		bool		m_collided;
	};

};

#endif /* __ADB_DEVICE_H */
