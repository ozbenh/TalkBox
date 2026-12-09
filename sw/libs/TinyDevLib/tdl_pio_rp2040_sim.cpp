/*
 * One emulated PIO block (tdl_pio_rp2040_sim.h)
 *
 * The instruction encodings and their behaviour are those of the RP2040
 * and RP2350 datasheets' PIO chapters.
 */
#include <cstdio>
#include <cstdlib>

#include <cstdio>
#include <cstdlib>

#include "tdl_pio_rp2040_sim.h"
#include "tdl_pio_rp2040.h"
#include "tdl_rp2040_sim.h"
#include "tdl_gpio_sim.h"

using namespace Tdl;
using namespace Tdl::Sim;

/* Major opcodes, instruction bits 15:13 */
enum {
	OP_JMP, OP_WAIT, OP_IN, OP_OUT, OP_PUSH_PULL, OP_MOV, OP_IRQ, OP_SET
};

/* Sources and destinations, as encoded */
enum { JMP_ALWAYS, JMP_NOT_X, JMP_X_DEC, JMP_NOT_Y, JMP_Y_DEC, JMP_X_NE_Y, JMP_PIN, JMP_NOT_OSRE };
enum { WAIT_GPIO, WAIT_PIN, WAIT_IRQ, WAIT_JMPPIN_V1 };
enum { IN_PINS, IN_X, IN_Y, IN_NULL, IN_RES4, IN_RES5, IN_ISR, IN_OSR };
enum { OUT_PINS, OUT_X, OUT_Y, OUT_NULL, OUT_PINDIRS, OUT_PC, OUT_ISR, OUT_EXEC };
enum { MOVD_PINS, MOVD_X, MOVD_Y, MOVD_PINDIRS_V1, MOVD_EXEC, MOVD_PC, MOVD_ISR, MOVD_OSR };
enum { MOVS_PINS, MOVS_X, MOVS_Y, MOVS_NULL, MOVS_RES4, MOVS_STATUS, MOVS_ISR, MOVS_OSR };
enum { MOVOP_NONE, MOVOP_INVERT, MOVOP_REVERSE, MOVOP_RES3 };
enum { SET_PINS, SET_X, SET_Y, SET_RES3, SET_PINDIRS, SET_RES5, SET_RES6, SET_RES7 };

/* Bits n and up cleared; n from 0 to 32 */
static inline uint32_t low_bits(uint32_t v, unsigned int n)
{
	return n >= 32 ? v : v & ((1u << n) - 1);
}

static inline uint32_t rotate_right(uint32_t v, unsigned int n)
{
	n &= 31;
	return n ? (v >> n) | (v << (32 - n)) : v;
}

static uint32_t reverse_bits(uint32_t v)
{
	uint32_t r = 0;

	for (int i = 0; i < 32; i++) {
		r = (r << 1) | (v & 1);
		v >>= 1;
	}
	return r;
}

void PioBlock::Fifo::push(uint32_t v)
{
	TDL_ASSERT(count < depth);
	data[(head + count) % (2 * FIFO_DEPTH)] = v;
	count++;
}

uint32_t PioBlock::Fifo::pop()
{
	TDL_ASSERT(count);
	uint32_t v = data[head];
	head = (head + 1) % (2 * FIFO_DEPTH);
	count--;
	return v;
}

PioSmConfig PioBlock::default_config()
{
	PioSmConfig c = {};

	c.clkdiv_int = 1;
	c.clkdiv_frac = 0;
	c.wrap_target = 0;
	c.wrap = MEM_SIZE - 1;
	c.in_shift_right = true;
	c.push_threshold = 32;
	c.out_shift_right = true;
	c.pull_threshold = 32;
	c.fifo_join = PioSmConfig::JOIN_NONE;
	c.status_sel = PioSmConfig::STATUS_TX;
	return c;
}

/* After a handler: still up? Raised again then */
struct Tdl::Sim::PioBlock::IrqModel : public Model {
	IrqModel(PioBlock *block) : Model(block->m_chip->board()), block(block) { }

	virtual void tick(unsigned int reasons)
	{
		SpinlockGuardIrq g(block->lock());

		block->update_irq_lines();
	}

	PioBlock *	block;
};

/* A state machine's clock enables */
struct Tdl::Sim::PioBlock::SmClock : public Clocked {
	SmClock(PioBlock *block, unsigned int sm)
		: Clocked(block->m_chip->sysclk()), block(block), sm(sm) { }

	virtual void clock(uint64_t edge)	{ block->sm_clock(sm, edge); }

	/* For the block */
	using Clocked::set_countdown;
	using Clocked::schedule_at;

	PioBlock *	block;
	unsigned int	sm;
};

/* The register stage: the pads take the latches a cycle after */
struct Tdl::Sim::PioBlock::LatchClock : public Clocked {
	LatchClock(PioBlock *block) : Clocked(block->m_chip->sysclk()), block(block) { }

	virtual void clock(uint64_t edge)	{ block->latch_clock(); }

	/* For the block */
	using Clocked::schedule_at;

	PioBlock *	block;
};

PioBlock::PioBlock(Rp2040 *chip, unsigned int index)
	: m_chip(chip), m_index(index), m_irqs(), m_irq_model(nullptr),
	  m_mem(), m_used(0), m_claimed(0),
	  m_irq(0), m_inte(), m_line(), m_out(0), m_oe(0), m_queue(), m_queued(0),
	  m_latch_clock(nullptr), m_pad_out(0), m_pad_oe(0), m_sms()
{
	for (Sm &s : m_sms) {
		s.config = default_config();
		s.enabled = false;
		s.pc = 0;
		s.x = s.y = s.isr = s.osr = 0;
		s.tx.depth = s.rx.depth = FIFO_DEPTH;
		s.tx.clear();
		s.rx.clear();
		s.clk_acc = 0;
		s.forced_cycle = UINT64_MAX;
		restart(&s);
	}
	for (unsigned int i = 0; i < SM_COUNT; i++)
		m_sms[i].clock = new SmClock(this, i);
	m_latch_clock = new LatchClock(this);
	m_irq_model = new IrqModel(this);
}

PioBlock::~PioBlock()
{
	delete m_irq_model;
	delete m_latch_clock;
	for (Sm &s : m_sms)
		delete s.clock;
}

int PioBlock::add_program(const uint16_t *instr, unsigned int length, int origin)
{
	TDL_ASSERT(length && length <= MEM_SIZE);
	uint32_t mask = length >= 32 ? ~0u : (1u << length) - 1;
	int offset = -1;

	if (origin >= 0) {
		if ((unsigned int)origin <= MEM_SIZE - length &&
		    !(m_used & (mask << origin)))
			offset = origin;
	} else {
		for (int i = MEM_SIZE - length; i >= 0; i--) {
			if (!(m_used & (mask << i))) {
				offset = i;
				break;
			}
		}
	}
	if (offset < 0)
		return -1;

	for (unsigned int i = 0; i < length; i++) {
		uint16_t in = instr[i];
		/* JMP addresses are relative to the program */
		if ((in >> 13) == OP_JMP)
			in += offset;
		m_mem[offset + i] = in;
	}
	m_used |= mask << offset;
	return offset;
}

int PioBlock::claim_sm()
{
	for (unsigned int i = 0; i < SM_COUNT; i++) {
		if (!(m_claimed & (1u << i))) {
			m_claimed |= 1u << i;
			return i;
		}
	}
	return -1;
}

/* What pio_sm_restart() clears */
void PioBlock::restart(Sm *s)
{
	s->isr = 0;
	s->isr_count = 0;
	s->osr_count = 32;
	s->delay = 0;
	s->irq_waiting = false;
	s->exec_pending = false;
	s->exec_forced = false;
}

void PioBlock::sm_init(unsigned int sm, unsigned int pc, const PioSmConfig *config)
{
	TDL_ASSERT(sm < SM_COUNT && pc < MEM_SIZE);
	Sm *s = &m_sms[sm];

	sm_set_enabled(sm, false);
	s->config = config ? *config : default_config();
	s->tx.depth = s->config.fifo_join == PioSmConfig::JOIN_TX ? 2 * FIFO_DEPTH :
		      s->config.fifo_join == PioSmConfig::JOIN_RX ? 0 : FIFO_DEPTH;
	s->rx.depth = s->config.fifo_join == PioSmConfig::JOIN_RX ? 2 * FIFO_DEPTH :
		      s->config.fifo_join == PioSmConfig::JOIN_TX ? 0 : FIFO_DEPTH;
	s->tx.clear();
	s->rx.clear();
	restart(s);
	s->pc = pc;
	update_irq_lines();
}

void PioBlock::sm_restart(unsigned int sm)
{
	TDL_ASSERT(sm < SM_COUNT);
	restart(&m_sms[sm]);
}

void PioBlock::sm_exec(unsigned int sm, uint16_t instr)
{
	TDL_ASSERT(sm < SM_COUNT);
	Sm *s = &m_sms[sm];

	s->exec_instr = instr;
	s->exec_pending = true;
	s->exec_forced = true;
	/* It runs on the next system cycle. If that is also one of the
	 * state machine's, it takes it, and the program waits for the
	 * one after (as measured on an RP2350, with no delay running).
	 */
	s->forced_cycle = m_chip->cycle_at(m_chip->sim()->now() + 1);
	run(sm);
	update_irq_lines();
}

void PioBlock::sm_set_enabled(unsigned int sm, bool enabled)
{
	TDL_ASSERT(sm < SM_COUNT);
	Sm *s = &m_sms[sm];

	if (enabled == s->enabled)
		return;
	s->enabled = enabled;
	if (!enabled) {
		s->clock->set_countdown(0);
		return;
	}
	/* The divider starts over: the first cycle is the next one */
	s->clk_acc = m_chip->cycle_at(m_chip->sim()->now()) << 8;
	s->clock->schedule_at(s->clk_acc >> 8);
}

void PioBlock::sm_set_pindirs(unsigned int sm, unsigned int base, unsigned int count, bool out)
{
	TDL_ASSERT(sm < SM_COUNT && count <= 32);
	write_latch(&m_oe, base, count, out ? ~0u : 0);
}

unsigned int PioBlock::tx_level(unsigned int sm) const
{
	TDL_ASSERT(sm < SM_COUNT);
	return m_sms[sm].tx.count;
}

unsigned int PioBlock::rx_level(unsigned int sm) const
{
	TDL_ASSERT(sm < SM_COUNT);
	return m_sms[sm].rx.count;
}

bool PioBlock::tx_full(unsigned int sm) const
{
	TDL_ASSERT(sm < SM_COUNT);
	return m_sms[sm].tx.full();
}

bool PioBlock::rx_empty(unsigned int sm) const
{
	TDL_ASSERT(sm < SM_COUNT);
	return m_sms[sm].rx.empty();
}

bool PioBlock::put(unsigned int sm, uint32_t data)
{
	TDL_ASSERT(sm < SM_COUNT);
	Sm *s = &m_sms[sm];

	if (s->tx.full())
		return false;
	s->tx.push(data);
	update_irq_lines();
	return true;
}

bool PioBlock::get(unsigned int sm, uint32_t *data)
{
	TDL_ASSERT(sm < SM_COUNT);
	Sm *s = &m_sms[sm];

	if (s->rx.empty())
		return false;
	*data = s->rx.pop();
	update_irq_lines();
	return true;
}

void PioBlock::clear_fifos(unsigned int sm)
{
	TDL_ASSERT(sm < SM_COUNT);
	m_sms[sm].tx.clear();
	m_sms[sm].rx.clear();
	update_irq_lines();
}

void PioBlock::set_irq_source(unsigned int n, unsigned int source, bool enabled)
{
	TDL_ASSERT(n < 2 && source < 12);
	if (enabled)
		m_inte[n] |= 1u << source;
	else
		m_inte[n] &= ~(1u << source);
	update_irq_lines();
}

void PioBlock::irq_force(unsigned int flag)
{
	TDL_ASSERT(flag < 8);
	m_irq |= 1u << flag;
	update_irq_lines();
}

void PioBlock::irq_clear(unsigned int flag)
{
	TDL_ASSERT(flag < 8);
	m_irq &= ~(1u << flag);
	update_irq_lines();
}

void PioBlock::update_irq_lines()
{
	uint32_t raw = (uint32_t)(m_irq & 0xf) << 8;

	for (unsigned int i = 0; i < SM_COUNT; i++) {
		if (!m_sms[i].rx.empty())
			raw |= 1u << i;
		if (!m_sms[i].tx.full())
			raw |= 1u << (4 + i);
	}
	for (unsigned int n = 0; n < 2; n++) {
		m_line[n] = raw & m_inte[n];
		/* Raising one already pending changes nothing */
		if (m_line[n] && m_irqs[n])
			m_irqs[n]->raise();
	}
}

void PioBlock::gpio_init(unsigned int pin)
{
	TDL_ASSERT(pin < Rp2040::GPIOS);
	gpio_set_function(pin, m_index + 1);
	gpio_set_peripheral(pin, (m_pad_out >> pin) & 1, (m_pad_oe >> pin) & 1);
}

/* count latches from base (wrapping at 32) take the low bits of value.
 * The pads take them on the next system cycle.
 */
void PioBlock::write_latch(uint32_t *latch, unsigned int base, unsigned int count, uint32_t value)
{
	uint32_t old = *latch;

	for (unsigned int i = 0; i < count && i < 32; i++) {
		unsigned int pin = (base + i) & 31;
		if ((value >> i) & 1)
			*latch |= 1u << pin;
		else
			*latch &= ~(1u << pin);
	}
	if (*latch == old)
		return;

	time_ps_t at = m_chip->cycle_time(m_chip->cycle_at(m_chip->sim()->now()) + 1);
	Latches *l;
	if (m_queued && m_queue[m_queued - 1].at == at) {
		/* Another write in the same cycle */
		l = &m_queue[m_queued - 1];
	} else {
		/* One a cycle, taken a cycle later: never more than 2 */
		TDL_ASSERT(m_queued < LATCH_QUEUE);
		l = &m_queue[m_queued++];
		l->at = at;
	}
	l->out = m_out;
	l->oe = m_oe;
	if (!m_latch_clock->scheduled())
		m_latch_clock->schedule_at(m_chip->cycle_at(m_queue[0].at));
}

/* The pads take the latches that are due */
void PioBlock::apply_latches()
{
	time_ps_t now = m_chip->sim()->now();

	while (m_queued && m_queue[0].at <= now) {
		uint32_t changed = (m_pad_out ^ m_queue[0].out) | (m_pad_oe ^ m_queue[0].oe);
		m_pad_out = m_queue[0].out;
		m_pad_oe = m_queue[0].oe;
		m_queued--;
		for (unsigned int i = 0; i < m_queued; i++)
			m_queue[i] = m_queue[i + 1];
		for (unsigned int pin = 0; changed; pin++, changed >>= 1) {
			if ((changed & 1) && pin < Rp2040::GPIOS &&
			    gpio_function(pin) == m_index + 1)
				gpio_set_peripheral(pin, (m_pad_out >> pin) & 1,
						    (m_pad_oe >> pin) & 1);
		}
	}
	if (m_queued)
		m_latch_clock->schedule_at(m_chip->cycle_at(m_queue[0].at));
}

uint32_t PioBlock::read_pins()
{
	uint32_t v = 0;

	for (unsigned int pin = 0; pin < 32; pin++)
		v |= (uint32_t)m_chip->read(pin) << pin;
	return v;
}

/* IN and MOV's PINS: from IN_BASE up */
uint32_t PioBlock::in_pins(const Sm *s)
{
	return rotate_right(read_pins(), s->config.in_base);
}

/* On the board's thread, on the state machine's clock enable */
void PioBlock::sm_clock(unsigned int sm, uint64_t edge)
{
	SpinlockGuardIrq g(&m_lock);

	/* Taken by a forced instruction */
	if (edge != m_sms[sm].forced_cycle)
		step(sm);
	/* It may have been disabled, or restarted */
	if (m_sms[sm].enabled && !m_sms[sm].clock->scheduled())
		schedule(&m_sms[sm]);
	update_irq_lines();
}

/* On the board's thread, a cycle after a latch changed */
void PioBlock::latch_clock()
{
	SpinlockGuardIrq g(&m_lock);

	apply_latches();
}

/* Its next clock enable */
void PioBlock::schedule(Sm *s)
{
	uint64_t div = (uint64_t)s->config.clkdiv_int * 256 + s->config.clkdiv_frac;

	s->clk_acc += div;
	s->clock->schedule_at(s->clk_acc >> 8);
}

void PioBlock::bad(unsigned int sm, uint16_t instr, const char *why)
{
	fprintf(stderr, "%s PIO%u SM%u, pc %u: instruction 0x%04x: %s\n",
		m_chip->name(), m_index, sm, m_sms[sm].pc, instr, why);
	abort();
}

/* The flag an IRQ or WAIT IRQ instruction means, from its index field */
unsigned int PioBlock::irq_flag(unsigned int sm, uint16_t instr, unsigned int index)
{
	unsigned int mode = (index >> 3) & 3;

	switch (mode) {
	case 0:
		return index & 7;
	case 2:		/* REL: the low 2 bits plus the SM number, mod 4 */
		return (index & 4) | ((index + sm) & 3);
	default:	/* PREV, NEXT */
		if (m_chip->pio_version() >= 1)
			bad(sm, instr, "IRQ PREV/NEXT (PIO v1) is not implemented");
		bad(sm, instr, "reserved IRQ index");
	}
}

void PioBlock::autopull(Sm *s)
{
	if (s->config.autopull && s->osr_count >= s->config.pull_threshold &&
	    !s->tx.empty()) {
		s->osr = s->tx.pop();
		s->osr_count = 0;
	}
}

void PioBlock::step(unsigned int sm)
{
	Sm *s = &m_sms[sm];

	if (s->delay) {
		s->delay--;
		/* Not an OUT cycle */
		autopull(s);
		return;
	}
	run(sm);
}

/* One instruction: the forced one if there is one, else the pc's */
void PioBlock::run(unsigned int sm)
{
	Sm *s = &m_sms[sm];
	bool from_exec = s->exec_pending;
	uint16_t instr = from_exec ? s->exec_instr : m_mem[s->pc];
	const PioSmConfig *c = &s->config;

	Result r = execute(sm, instr);

	/* Delay and side-set share bits 12:8. Side-set takes effect even
	 * if the instruction stalls, and over its OUT or SET to the same
	 * pins: so after it.
	 */
	unsigned int field = (instr >> 8) & 0x1f;
	unsigned int delay_bits = 5 - c->sideset_count;
	unsigned int side_bits = c->sideset_count - (c->sideset_opt ? 1 : 0);
	unsigned int delay = low_bits(field, delay_bits);
	if (side_bits && (!c->sideset_opt || (field & 0x10))) {
		uint32_t side = low_bits(field >> delay_bits, side_bits);
		write_latch(c->sideset_pindirs ? &m_oe : &m_out,
			    c->sideset_base, side_bits, side);
	}

	/* Autopull on any cycle but an OUT's, which does its own */
	if ((instr >> 13) != OP_OUT)
		autopull(s);

	switch (r) {
	case STALL:
		return;
	case EXEC:
		/* The EXEC's own delay is ignored */
		if (!from_exec)
			s->pc = s->pc == c->wrap ? c->wrap_target : (s->pc + 1) % MEM_SIZE;
		return;
	case JUMP:
		break;
	case DONE:
		/* An instruction run by EXEC leaves the pc alone */
		if (!from_exec)
			s->pc = s->pc == c->wrap ? c->wrap_target : (s->pc + 1) % MEM_SIZE;
		break;
	}
	if (from_exec) {
		s->exec_pending = false;
		/* A forced instruction's delay is ignored, and leaves the
		 * program's alone
		 */
		if (s->exec_forced) {
			s->exec_forced = false;
			return;
		}
	}
	s->delay = delay;
}

PioBlock::Result PioBlock::execute(unsigned int sm, uint16_t instr)
{
	Sm *s = &m_sms[sm];
	const PioSmConfig *c = &s->config;
	unsigned int op = instr >> 13;
	unsigned int arg1 = (instr >> 5) & 7;
	unsigned int arg2 = instr & 0x1f;
	/* Bit counts: 0 means 32 */
	unsigned int bits = arg2 ? arg2 : 32;
	uint32_t data = 0;

	switch (op) {
	case OP_JMP: {
		bool take = false;

		switch (arg1) {
		case JMP_ALWAYS:	take = true; break;
		case JMP_NOT_X:		take = !s->x; break;
		case JMP_X_DEC:		take = s->x != 0; s->x--; break;
		case JMP_NOT_Y:		take = !s->y; break;
		case JMP_Y_DEC:		take = s->y != 0; s->y--; break;
		case JMP_X_NE_Y:	take = s->x != s->y; break;
		case JMP_PIN:		take = m_chip->read(c->jmp_pin); break;
		case JMP_NOT_OSRE:	take = s->osr_count < c->pull_threshold; break;
		}
		if (!take)
			return DONE;
		s->pc = arg2;
		return JUMP;
	}

	case OP_WAIT: {
		bool pol = (instr >> 7) & 1;
		unsigned int src = (instr >> 5) & 3;
		bool level;

		switch (src) {
		case WAIT_GPIO:
			level = m_chip->read(arg2);
			break;
		case WAIT_PIN:
			level = m_chip->read((c->in_base + arg2) & 31);
			break;
		case WAIT_IRQ: {
			unsigned int flag = irq_flag(sm, instr, arg2);
			level = (m_irq >> flag) & 1;
			if (level == pol && pol)
				m_irq &= ~(1u << flag);
			break;
		}
		default:
			if (m_chip->pio_version() >= 1)
				bad(sm, instr, "WAIT JMPPIN (PIO v1) is not implemented");
			bad(sm, instr, "reserved WAIT source");
		}
		return level == pol ? DONE : STALL;
	}

	case OP_IN: {
		switch (arg1) {
		case IN_PINS:	data = in_pins(s); break;
		case IN_X:	data = s->x; break;
		case IN_Y:	data = s->y; break;
		case IN_NULL:	data = 0; break;
		case IN_ISR:	data = s->isr; break;
		case IN_OSR:	data = s->osr; break;
		default:	bad(sm, instr, "reserved IN source");
		}
		data = low_bits(data, bits);

		/* Autopush stalls, without shifting, while the RX FIFO is full */
		unsigned int count = s->isr_count + bits;
		if (count > 32)
			count = 32;
		bool push = c->autopush && count >= c->push_threshold;
		if (push && s->rx.full())
			return STALL;

		if (bits == 32)
			s->isr = data;
		else if (c->in_shift_right)
			s->isr = (s->isr >> bits) | (data << (32 - bits));
		else
			s->isr = (s->isr << bits) | data;
		s->isr_count = count;
		if (push) {
			s->rx.push(s->isr);
			s->isr = 0;
			s->isr_count = 0;
		}
		return DONE;
	}

	case OP_OUT: {
		/* Autopull: an empty OSR is refilled, if there is data, and
		 * the OUT stalls either way: it runs on the next cycle
		 */
		if (c->autopull && s->osr_count >= c->pull_threshold) {
			autopull(s);
			return STALL;
		}

		if (bits == 32) {
			data = s->osr;
			s->osr = 0;
		} else if (c->out_shift_right) {
			data = low_bits(s->osr, bits);
			s->osr >>= bits;
		} else {
			data = s->osr >> (32 - bits);
			s->osr <<= bits;
		}
		s->osr_count += bits;
		if (s->osr_count > 32)
			s->osr_count = 32;

		Result r = DONE;
		switch (arg1) {
		case OUT_PINS:
			write_latch(&m_out, c->out_base, c->out_count, data);
			break;
		case OUT_X:	s->x = data; break;
		case OUT_Y:	s->y = data; break;
		case OUT_NULL:	break;
		case OUT_PINDIRS:
			write_latch(&m_oe, c->out_base, c->out_count, data);
			break;
		case OUT_PC:
			s->pc = data & 31;
			r = JUMP;
			break;
		case OUT_ISR:
			s->isr = data;
			s->isr_count = bits;
			break;
		case OUT_EXEC:
			s->exec_instr = data;
			s->exec_pending = true;
			s->exec_forced = false;
			r = EXEC;
			break;
		}
		/* ...and refilled after, if there is data */
		autopull(s);
		return r;
	}

	case OP_PUSH_PULL: {
		bool pull = (instr >> 7) & 1;
		bool if_cond = (instr >> 6) & 1;
		bool block = (instr >> 5) & 1;

		if (instr & 0x1f) {
			if (m_chip->pio_version() >= 1 && (instr & 0x10))
				bad(sm, instr, "MOV to or from the RX FIFO (PIO v1) is not implemented");
			bad(sm, instr, "reserved PUSH/PULL bits");
		}

		if (!pull) {
			/* IFFULL: only once the threshold is reached */
			if (if_cond && s->isr_count < c->push_threshold)
				return DONE;
			if (s->rx.full()) {
				if (block)
					return STALL;
			} else {
				s->rx.push(s->isr);
			}
			s->isr = 0;
			s->isr_count = 0;
			return DONE;
		}

		/* With autopull, PULL does nothing if the OSR is full */
		if (c->autopull && s->osr_count == 0)
			return DONE;
		/* IFEMPTY: only once the threshold is reached */
		if (if_cond && s->osr_count < c->pull_threshold)
			return DONE;
		if (s->tx.empty()) {
			if (block)
				return STALL;
			/* Non blocking from an empty FIFO: X */
			s->osr = s->x;
		} else {
			s->osr = s->tx.pop();
		}
		s->osr_count = 0;
		return DONE;
	}

	case OP_MOV: {
		unsigned int dst = arg1;
		unsigned int mop = (instr >> 3) & 3;
		unsigned int src = instr & 7;

		switch (src) {
		case MOVS_PINS:		data = in_pins(s); break;
		case MOVS_X:		data = s->x; break;
		case MOVS_Y:		data = s->y; break;
		case MOVS_NULL:		data = 0; break;
		case MOVS_STATUS: {
			unsigned int level = c->status_sel == PioSmConfig::STATUS_TX ?
					     s->tx.count : s->rx.count;
			data = level < c->status_n ? ~0u : 0;
			break;
		}
		case MOVS_ISR:		data = s->isr; break;
		case MOVS_OSR:		data = s->osr; break;
		default:		bad(sm, instr, "reserved MOV source");
		}

		switch (mop) {
		case MOVOP_NONE:	break;
		case MOVOP_INVERT:	data = ~data; break;
		case MOVOP_REVERSE:	data = reverse_bits(data); break;
		default:		bad(sm, instr, "reserved MOV operation");
		}

		switch (dst) {
		case MOVD_PINS:
			write_latch(&m_out, c->out_base, c->out_count, data);
			return DONE;
		case MOVD_X:	s->x = data; return DONE;
		case MOVD_Y:	s->y = data; return DONE;
		case MOVD_EXEC:
			s->exec_instr = data;
			s->exec_pending = true;
			s->exec_forced = false;
			return EXEC;
		case MOVD_PC:
			s->pc = data & 31;
			return JUMP;
		case MOVD_ISR:
			s->isr = data;
			s->isr_count = 0;
			return DONE;
		case MOVD_OSR:
			s->osr = data;
			s->osr_count = 0;
			return DONE;
		default:
			if (m_chip->pio_version() >= 1)
				bad(sm, instr, "MOV PINDIRS (PIO v1) is not implemented");
			bad(sm, instr, "reserved MOV destination");
		}
	}

	case OP_IRQ: {
		bool clear = (instr >> 6) & 1;
		bool wait = (instr >> 5) & 1;

		if (instr & 0x80)
			bad(sm, instr, "reserved IRQ bit");
		unsigned int bit = 1u << irq_flag(sm, instr, arg2);

		if (clear) {
			m_irq &= ~bit;
			return DONE;
		}
		/* Set it, then with WAIT, wait for someone to clear it */
		if (!s->irq_waiting) {
			m_irq |= bit;
			if (!wait)
				return DONE;
			s->irq_waiting = true;
			return STALL;
		}
		if (m_irq & bit)
			return STALL;
		s->irq_waiting = false;
		return DONE;
	}

	case OP_SET:
		switch (arg1) {
		case SET_PINS:
			write_latch(&m_out, c->set_base, c->set_count, arg2);
			break;
		case SET_X:	s->x = arg2; break;
		case SET_Y:	s->y = arg2; break;
		case SET_PINDIRS:
			write_latch(&m_oe, c->set_base, c->set_count, arg2);
			break;
		default:	bad(sm, instr, "reserved SET destination");
		}
		return DONE;
	}
	bad(sm, instr, "can't happen");
}

/*
 * The firmware's side (tdl_pio_rp2040.h): each call on a block takes its
 * spinlock, with the calling core masked
 */
[[noreturn]] static void pio_panic(const char *what)
{
	fprintf(stderr, "PIO: %s\n", what);
	abort();
}

static Rp2040 *chip()
{
	Rp2040 *c = Rp2040::get();

	if (!c)
		pio_panic("no simulated chip (Tdl::Sim::Rp2040)");
	return c;
}

Pio::Block Tdl::Pio::block(unsigned int n)
{
	if (n >= chip()->pio_count())
		pio_panic("no such PIO block on this chip");
	return chip()->pio(n);
}

uint32_t Tdl::Pio::sys_clk_hz()
{
	return chip()->sys_clk_hz();
}

int Tdl::Pio::add_program(Block b, const Program *p)
{
	SpinlockGuardIrq g(b->lock());
	int offset = b->add_program(p->instructions, p->length, -1);

	if (offset < 0)
		pio_panic("no room for the PIO program");
	return offset;
}

Pio::Config Tdl::Pio::default_config(const Program *p, unsigned int offset)
{
	Config c = PioBlock::default_config();

	c.wrap_target = offset + p->wrap_target;
	c.wrap = offset + p->wrap;
	return c;
}

void Tdl::Pio::config_in_pins(Config *c, unsigned int base)
{
	c->in_base = base;
}

void Tdl::Pio::config_jmp_pin(Config *c, unsigned int pin)
{
	c->jmp_pin = pin;
}

void Tdl::Pio::config_set_pins(Config *c, unsigned int base, unsigned int count)
{
	c->set_base = base;
	c->set_count = count;
}

void Tdl::Pio::config_out_pins(Config *c, unsigned int base, unsigned int count)
{
	c->out_base = base;
	c->out_count = count;
}

/* As the SDK: the integer part, then the fraction rounded down to 1/256 */
void Tdl::Pio::config_clkdiv(Config *c, float div)
{
	if (div < 1 || div > 65536)
		pio_panic("clock divider out of range");
	c->clkdiv_int = (uint32_t)div;
	c->clkdiv_frac = (uint8_t)((div - (float)c->clkdiv_int) * 256);
}

void Tdl::Pio::config_in_shift(Config *c, bool right, bool autopush, unsigned int threshold)
{
	if (threshold < 1 || threshold > 32)
		pio_panic("push threshold out of range");
	c->in_shift_right = right;
	c->autopush = autopush;
	c->push_threshold = threshold;
}

void Tdl::Pio::config_out_shift(Config *c, bool right, bool autopull, unsigned int threshold)
{
	if (threshold < 1 || threshold > 32)
		pio_panic("pull threshold out of range");
	c->out_shift_right = right;
	c->autopull = autopull;
	c->pull_threshold = threshold;
}

void Tdl::Pio::config_fifo_join(Config *c, Join join)
{
	c->fifo_join = join == JOIN_TX ? PioSmConfig::JOIN_TX :
		       join == JOIN_RX ? PioSmConfig::JOIN_RX : PioSmConfig::JOIN_NONE;
}

int Tdl::Pio::claim_sm(Block b, bool required)
{
	SpinlockGuardIrq g(b->lock());
	int sm = b->claim_sm();

	if (sm < 0 && required)
		pio_panic("no PIO state machine free");
	return sm;
}

void Tdl::Pio::gpio_init(Block b, unsigned int pin)
{
	SpinlockGuardIrq g(b->lock());

	b->gpio_init(pin);
}

void Tdl::Pio::gpio_release(Block b, unsigned int pin)
{
	Sim::gpio_set_function(pin, Sim::GPIO_FUNC_SIO);
}

void Tdl::Pio::sm_set_pindirs(Block b, unsigned int sm, unsigned int base, unsigned int count,
			      bool out)
{
	SpinlockGuardIrq g(b->lock());

	b->sm_set_pindirs(sm, base, count, out);
}

void Tdl::Pio::sm_init(Block b, unsigned int sm, unsigned int pc, const Config *c)
{
	SpinlockGuardIrq g(b->lock());

	b->sm_init(sm, pc, c);
}

void Tdl::Pio::sm_set_enabled(Block b, unsigned int sm, bool enabled)
{
	SpinlockGuardIrq g(b->lock());

	b->sm_set_enabled(sm, enabled);
}

void Tdl::Pio::sm_restart(Block b, unsigned int sm)
{
	SpinlockGuardIrq g(b->lock());

	b->sm_restart(sm);
}

void Tdl::Pio::sm_exec(Block b, unsigned int sm, uint16_t instr)
{
	SpinlockGuardIrq g(b->lock());

	b->sm_exec(sm, instr);
}

bool Tdl::Pio::sm_rx_empty(Block b, unsigned int sm)
{
	SpinlockGuardIrq g(b->lock());

	return b->rx_empty(sm);
}

bool Tdl::Pio::sm_tx_full(Block b, unsigned int sm)
{
	SpinlockGuardIrq g(b->lock());

	return b->tx_full(sm);
}

unsigned int Tdl::Pio::sm_rx_level(Block b, unsigned int sm)
{
	SpinlockGuardIrq g(b->lock());

	return b->rx_level(sm);
}

/* An empty FIFO reads as 0, as on the chip */
uint32_t Tdl::Pio::sm_get(Block b, unsigned int sm)
{
	SpinlockGuardIrq g(b->lock());
	uint32_t v = 0;

	b->get(sm, &v);
	return v;
}

void Tdl::Pio::sm_put(Block b, unsigned int sm, uint32_t data)
{
	SpinlockGuardIrq g(b->lock());

	b->put(sm, data);
}

void Tdl::Pio::sm_clear_fifos(Block b, unsigned int sm)
{
	SpinlockGuardIrq g(b->lock());

	b->clear_fifos(sm);
}

void Tdl::Pio::set_irq_source(Block b, unsigned int line, unsigned int source, bool enabled)
{
	SpinlockGuardIrq g(b->lock());

	b->set_irq_source(line, source, enabled);
}

void Tdl::Pio::irq_force(Block b, unsigned int flag)
{
	SpinlockGuardIrq g(b->lock());

	b->irq_force(flag);
}

void Tdl::Pio::irq_clear(Block b, unsigned int flag)
{
	SpinlockGuardIrq g(b->lock());

	b->irq_clear(flag);
}

/*
 * InterruptPio in the simulator (tdl_pio_rp2040.h): one of the emulated
 * block's lines, raised while it is up
 */
Tdl::InterruptPio::InterruptPio(Pio::Block block, unsigned int line)
	: m_block(block->index()), m_line(line)
{
	TDL_ASSERT(line < 2);
	TDL_ASSERT(!block->m_irqs[line]);
	block->m_irqs[line] = this;
	set_source(block->m_irq_model, true);
}

Tdl::InterruptPio::~InterruptPio()
{
	shutdown();
	Rp2040::get()->pio(m_block)->m_irqs[m_line] = nullptr;
}

void Tdl::InterruptPio::hw_enable(bool on)
{
}

void Tdl::InterruptPio::hw_set_priority(unsigned int level)
{
}
