/*
 * The simulated board (tdl_sim_board.h)
 *
 * Writes and marks from other threads: the value first (release), then
 * the net's or object's atomic dirty mark, then the board's global flag
 * (release). The board exchanges the global flag (acquire) before it
 * scans, and each mark before it reads what it covers, so a write that
 * lands meanwhile is seen at the next instant, never lost.
 */
#include <cstdio>
#include <cstdlib>

#include "tdl_sim_board.h"
#include "tdl_core.h"
#include "tdl_interrupt.h"

using namespace Tdl;
using namespace Tdl::Sim;

/* Passes in one instant before it is cut short */
#define SIM_BOARD_MAX_PASSES	1000

namespace {
	/* The board */
	std::atomic<Board *> s_board;

	/* The board whose instant loop this thread runs */
	thread_local Board *s_inside;

	struct InsideScope {
		InsideScope(Board *b) : prev(s_inside)	{ s_inside = b; }
		~InsideScope()				{ s_inside = prev; }
		Board *prev;
	};

	inline uint64_t mul_div(uint64_t a, uint64_t b, uint64_t c, bool up)
	{
		unsigned __int128 p = (unsigned __int128)a * b;

		if (up)
			p += c - 1;
		return (uint64_t)(p / c);
	}

	const uint64_t PS_PER_S = 1000000000000ull;
}

/* What the net knows of a pin: freed with the board only */
struct Tdl::Sim::SimPin {
	std::atomic<int>	state;
	std::atomic<bool>	dead;
	std::atomic<Object *>	watcher;
	bool			passive;
	const char *		name;
	/* On its net, and on the board */
	SimPin *		next;
	SimPin *		next_all;
};

/*
 * Nets
 */
Tdl::Sim::Net::Net(Board *board, const char *name)
	: m_board(board), m_name(name), m_pins(nullptr), m_level(UNDEFINED),
	  m_ext_dirty(false), m_listed(false), m_next_dirty(nullptr),
	  m_touched(false), m_next_touched(nullptr), m_conflict(false),
	  m_logged(false)
{
	Lock l;

	m_next_all = board->m_nets;
	board->m_nets = this;
}

Tdl::Sim::Net::~Net()
{
	Lock l;

	for (Net **n = &m_board->m_nets; *n; n = &(*n)->m_next_all) {
		if (*n == this) {
			*n = m_next_all;
			break;
		}
	}
	for (Net **n = &m_board->m_dirty; *n; n = &(*n)->m_next_dirty) {
		if (*n == this) {
			*n = m_next_dirty;
			break;
		}
	}
	for (Net **n = &m_board->m_touched; *n; n = &(*n)->m_next_touched) {
		if (*n == this) {
			*n = m_next_touched;
			break;
		}
	}
}

Net::Level Tdl::Sim::Net::compute(bool *conflict) const
{
	bool dh = false, dl = false, ph = false, pl = false;

	for (SimPin *p = m_pins.load(std::memory_order_acquire); p; p = p->next) {
		if (p->dead.load(std::memory_order_relaxed))
			continue;
		switch (p->state.load(std::memory_order_acquire)) {
		case Pin::DRIVE_HIGH:	dh = true;	break;
		case Pin::DRIVE_LOW:	dl = true;	break;
		case Pin::PULL_HIGH:	ph = true;	break;
		case Pin::PULL_LOW:	pl = true;	break;
		default:				break;
		}
	}
	*conflict = (dh && dl) || (!dh && !dl && ph && pl);
	if (dh || dl)
		return dh && dl ? UNDEFINED : dh ? HIGH : LOW;
	if (ph || pl)
		return ph && pl ? UNDEFINED : ph ? HIGH : LOW;
	return UNDEFINED;
}

Net::Level Tdl::Sim::Net::peek() const
{
	bool conflict;
	Level l = compute(&conflict);

	/* Possibly a moment between two drivers: the board will say */
	return l == UNDEFINED ? level() : l;
}

bool Tdl::Sim::Net::get() const
{
	Level l = peek();

	return l == UNDEFINED ? UNDEFINED_READ : l == HIGH;
}

/*
 * Pins
 */
Tdl::Sim::Pin::Pin(Net *net, const char *name, State state, Object *watcher, bool passive)
	: m_net(net), m_pin(new SimPin)
{
	Lock l;

	m_pin->passive = passive;
	m_pin->state.store(state, std::memory_order_relaxed);
	m_pin->dead.store(false, std::memory_order_relaxed);
	m_pin->watcher.store(watcher, std::memory_order_relaxed);
	m_pin->name = name;
	m_pin->next = net->m_pins.load(std::memory_order_relaxed);
	m_pin->next_all = net->m_board->m_pins;
	net->m_board->m_pins = m_pin;
	/* Published whole: a reader sees the old list or the new one */
	net->m_pins.store(m_pin, std::memory_order_release);
	set(state);
}

Tdl::Sim::Pin::~Pin()
{
	Lock l;

	m_pin->watcher.store(nullptr, std::memory_order_relaxed);
	m_pin->dead.store(true, std::memory_order_relaxed);
	set(HIZ);
}

void Tdl::Sim::Pin::set(State state)
{
	Board *b = m_net->m_board;

	m_pin->state.store(state, std::memory_order_release);
	if (b->inside()) {
		b->dirty_net(m_net);
		return;
	}
	m_net->m_ext_dirty.store(true, std::memory_order_release);
	b->m_ext.store(true, std::memory_order_release);
}

Pin::State Tdl::Sim::Pin::state() const
{
	return (State)m_pin->state.load(std::memory_order_acquire);
}

/*
 * Objects
 */
Tdl::Sim::Object::Object(Board *board)
	: m_board(board), m_reasons(0), m_listed(false), m_next_marked(nullptr),
	  m_ext_reasons(0), m_ext_dirty(false)
{
	Lock l;

	m_next_all = board->m_objects;
	board->m_objects = this;
}

Tdl::Sim::Object::~Object()
{
	Lock l;

	for (Object **o = &m_board->m_objects; *o; o = &(*o)->m_next_all) {
		if (*o == this) {
			*o = m_next_all;
			break;
		}
	}
	if (m_listed) {
		for (Object **o = &m_board->m_marked; *o; o = &(*o)->m_next_marked) {
			if (*o == this) {
				*o = m_next_marked;
				break;
			}
		}
	}
}

void Tdl::Sim::Object::mark(unsigned int reasons)
{
	Board *b = m_board;

	if (b->inside()) {
		b->mark_object(this, reasons);
		return;
	}
	m_ext_reasons.fetch_or(reasons, std::memory_order_release);
	m_ext_dirty.store(true, std::memory_order_release);
	b->m_ext.store(true, std::memory_order_release);
}

/*
 * Wake-ups
 */
Tdl::Sim::Wakeup::Wakeup(Object *obj, unsigned int id)
	: m_timer(obj->board()->scheduler(), this), m_obj(obj), m_id(id),
	  m_hz(0), m_n(0)
{
	TDL_ASSERT(id < 30);
}

Tdl::Sim::Wakeup::~Wakeup()
{
	cancel();
}

void Tdl::Sim::Wakeup::at(time_ps_t t)
{
	Lock l;
	time_ps_t now = m_obj->board()->now();

	m_hz = 0;
	m_timer.start(t > now ? t : now);
}

void Tdl::Sim::Wakeup::after(time_ps_t delay)
{
	Lock l;

	at(m_obj->board()->now() + delay);
}

void Tdl::Sim::Wakeup::every(uint64_t hz)
{
	TDL_ASSERT(hz);
	Lock l;
	time_ps_t now = m_obj->board()->now();

	m_hz = hz;
	m_n = mul_div(now, hz, PS_PER_S, false) + 1;
	m_timer.start(mul_div(m_n, PS_PER_S, hz, true));
}

void Tdl::Sim::Wakeup::cancel()
{
	Lock l;

	m_hz = 0;
	m_timer.cancel();
}

/* On the board's thread, with the lock held */
void Tdl::Sim::Wakeup::expired(Timer *timer)
{
	m_obj->mark(Object::reason_wakeup(m_id));
	if (m_hz) {
		m_n++;
		m_timer.start(mul_div(m_n, PS_PER_S, m_hz, true));
	}
}

/*
 * Clocks and clocked objects
 */
Tdl::Sim::Clk::Clk(Board *board, uint64_t hz)
	: m_board(board), m_hz(hz), m_timer(board->scheduler(), this),
	  m_armed(Clocked::NONE), m_in_edge(false)
{
	TDL_ASSERT(hz);
}

Tdl::Sim::Clk::~Clk()
{
	Lock l;

	TDL_ASSERT(m_objs.empty());
	m_timer.cancel();
}

time_ps_t Tdl::Sim::Clk::edge_time(uint64_t n) const
{
	return mul_div(n, PS_PER_S, m_hz, true);
}

uint64_t Tdl::Sim::Clk::edge_after(time_ps_t t) const
{
	return mul_div(t, m_hz, PS_PER_S, false) + 1;
}

/* With the lock held. During expired(), do nothing: expired() calls it at the end */
void Tdl::Sim::Clk::reschedule()
{
	uint64_t next = Clocked::NONE;

	if (m_in_edge)
		return;

	for (Clocked *c : m_objs)
		if (c->m_next < next)
			next = c->m_next;
	if (next == m_armed && (next == Clocked::NONE || m_timer.running()))
		return;
	m_armed = next;
	if (next == Clocked::NONE)
		m_timer.cancel();
	else
		m_timer.start(edge_time(next), Timer::EDGE);
}

/*
 * On the board's thread, with the lock held: the edge. Its timer is in
 * the EDGE phase, before anything else at this instant: the objects
 * clocked see the nets as the previous instant left them, and what they
 * write is resolved with the rest of the instant.
 */
void Tdl::Sim::Clk::expired(Timer *timer)
{
	uint64_t edge = m_armed;

	m_armed = Clocked::NONE;
	m_in_edge = true;
	for (Clocked *c : m_objs) {
		if (c->m_next != edge)
			continue;
		c->m_next = Clocked::NONE;
		c->m_last = edge;
		c->m_in_clock = true;
		c->clock(edge);
		c->m_in_clock = false;
	}
	m_in_edge = false;
	reschedule();
}

Tdl::Sim::Clocked::Clocked(Clk *clk)
	: Object(clk->m_board), m_clk(clk), m_next(NONE), m_last(NONE), m_div(1),
	  m_in_clock(false)
{
	Lock l;

	clk->m_objs.push_back(this);
}

Tdl::Sim::Clocked::~Clocked()
{
	Lock l;

	for (auto i = m_clk->m_objs.begin(); i != m_clk->m_objs.end(); i++) {
		if (*i == this) {
			m_clk->m_objs.erase(i);
			break;
		}
	}
	m_clk->reschedule();
}

void Tdl::Sim::Clocked::set_countdown(unsigned int edges)
{
	Lock l;
	uint64_t base = m_in_clock ? m_last : m_clk->edge_after(board()->now()) - 1;

	if (!edges) {
		m_next = NONE;
	} else {
		m_next = base + edges;
		m_div = edges;
	}
	m_clk->reschedule();
}

void Tdl::Sim::Clocked::schedule_at(uint64_t edge)
{
	Lock l;

	m_next = edge;
	m_clk->reschedule();
}

/* Back on the clock at the next edge of its own grid, strictly after now */
void Tdl::Sim::Clocked::tick(unsigned int reasons)
{
	if (m_next != NONE)
		return;

	uint64_t e = m_clk->edge_after(board()->now());
	if (m_div > 1 && m_last != NONE)
		e = m_last + (e - m_last + m_div - 1) / m_div * m_div;
	m_next = e;
	m_clk->reschedule();
}

/*
 * The board
 */
Tdl::Sim::Board::Board(Scheduler::Pace pace)
	: m_sched(pace), m_ext(false), m_nets(nullptr), m_objects(nullptr),
	  m_pins(nullptr), m_gpios(nullptr), m_dirty(nullptr), m_touched(nullptr), m_marked(nullptr),
	  m_stop(false), m_conflicts(0), m_undefined(0), m_unsettled(0),
	  m_instants(0)
{
	Board *none = nullptr;

	/* Only one board */
	if (!s_board.compare_exchange_strong(none, this)) {
		fprintf(stderr, "[board] a second board can't be created\n");
		abort();
	}
	m_sched.set_hook(this);
	m_gpios = gpio_bank_create(this);
}

Board *Tdl::Sim::Board::get()
{
	return s_board.load(std::memory_order_acquire);
}

Tdl::Sim::Board::~Board()
{
	stop();
	gpio_bank_destroy(m_gpios);
	m_sched.set_hook(nullptr);
	s_board.store(nullptr, std::memory_order_release);
	while (m_pins) {
		SimPin *p = m_pins;
		m_pins = p->next_all;
		delete p;
	}
}

bool Tdl::Sim::Board::inside() const
{
	return s_inside == this;
}

void Tdl::Sim::Board::poll()
{
	/* Polled from a core's loop: that core is masked while the board
	 * runs, so its interrupts wait for the end of the instant
	 */
	Core *core = Core::current();
	Core::irq_state_t s = core ? Core::mask() : 0;

	{
		InsideScope in(this);

		/* Something from another thread: an instant now */
		if (m_ext.load(std::memory_order_acquire)) {
			Lock l;

			m_sched.catch_up();
			instant();
		} else {
			/* Or the timers due, then an instant (settle()) */
			m_sched.poll();
		}
	}

	/* The lock released: the interrupts raised meanwhile */
	for (Interrupt *irq : m_deliver)
		irq->deliver();
	m_deliver.clear();
	if (core)
		Core::unmask(s);
}

void Tdl::Sim::Board::start_thread()
{
	m_stop.store(false, std::memory_order_relaxed);
	m_thread = std::thread([this]() {
		InsideScope in(this);

		while (!m_stop.load(std::memory_order_acquire))
			poll();
	});
}

void Tdl::Sim::Board::stop()
{
	if (!m_thread.joinable())
		return;
	m_stop.store(true, std::memory_order_release);
	m_thread.join();
}

/* After the timers due now ran, with the lock held */
void Tdl::Sim::Board::settle()
{
	instant();
}

void Tdl::Sim::Board::dirty_net(Net *net)
{
	if (net->m_listed)
		return;
	net->m_listed = true;
	net->m_next_dirty = m_dirty;
	m_dirty = net;
}

void Tdl::Sim::Board::mark_object(Object *obj, unsigned int reasons)
{
	obj->m_reasons |= reasons;
	if (obj->m_listed)
		return;
	obj->m_listed = true;
	obj->m_next_marked = m_marked;
	m_marked = obj;
}

/* What other threads marked: their reasons are taken at the tick */
void Tdl::Sim::Board::external()
{
	if (!m_ext.exchange(false, std::memory_order_acquire))
		return;
	for (Net *n = m_nets; n; n = n->m_next_all)
		if (n->m_ext_dirty.load(std::memory_order_acquire))
			dirty_net(n);
	for (Object *o = m_objects; o; o = o->m_next_all)
		if (o->m_ext_dirty.exchange(false, std::memory_order_acquire))
			mark_object(o, 0);
}

/* With the lock held, on the board's thread */
void Tdl::Sim::Board::instant()
{
	m_instants++;
	for (unsigned int pass = 0; ; pass++) {
		bool first = pass == 0;

		if (first)
			external();

		/* Resolve */
		Net *dirty = m_dirty;
		m_dirty = nullptr;
		while (dirty) {
			Net *n = dirty;
			dirty = n->m_next_dirty;
			n->m_listed = false;
			n->m_ext_dirty.exchange(false, std::memory_order_acquire);

			bool conflict;
			Net::Level l = n->compute(&conflict);
			n->m_conflict = conflict;
			if (!n->m_touched) {
				n->m_touched = true;
				n->m_next_touched = m_touched;
				m_touched = n;
			}
			if (l == n->level())
				continue;
			n->m_level.store(l, std::memory_order_release);
			for (SimPin *p = n->m_pins.load(std::memory_order_relaxed); p; p = p->next) {
				Object *w = p->watcher.load(std::memory_order_relaxed);
				if (w)
					mark_object(w, Object::REASON_PIN);
			}
		}

		/* Tick what was marked */
		Object *marked = m_marked;
		m_marked = nullptr;
		while (marked) {
			Object *o = marked;
			marked = o->m_next_marked;
			o->m_listed = false;
			unsigned int reasons = o->m_reasons |
				o->m_ext_reasons.exchange(0, std::memory_order_acquire);
			o->m_reasons = 0;
			o->tick(reasons);
		}

		if (!m_dirty && !m_marked)
			break;
		if (pass + 1 >= SIM_BOARD_MAX_PASSES) {
			m_unsettled++;
			fprintf(stderr, "[board] %.3f us: the instant doesn't settle, cut short\n",
				now() / 1e6);
			break;
		}
	}
	log_nets();
}

/* On the settled state: undefined nets, once each time they become so */
void Tdl::Sim::Board::log_nets()
{
	while (m_touched) {
		Net *n = m_touched;
		m_touched = n->m_next_touched;
		n->m_touched = false;

		if (n->level() != Net::UNDEFINED) {
			n->m_logged = false;
			continue;
		}
		if (n->m_logged)
			continue;
		/* Floating matters only if something reads it */
		if (!n->m_conflict) {
			bool read = false;
			for (SimPin *p = n->m_pins.load(std::memory_order_relaxed); p; p = p->next)
				read |= !p->passive &&
					p->watcher.load(std::memory_order_relaxed) != nullptr;
			if (!read)
				continue;
		}
		n->m_logged = true;
		if (n->m_conflict)
			m_conflicts++;
		else
			m_undefined++;
		fprintf(stderr, "[board] %.3f us: net %s %s\n", now() / 1e6, n->m_name,
			n->m_conflict ? "in conflict" : "floating");
	}
}
