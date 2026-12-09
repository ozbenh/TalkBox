#ifndef __HID_DEVICE_H
#define __HID_DEVICE_H

/*
 * This is the base class for our HID device tracking objects. USB and BT each have a
 * subclass that handles the bus specific bits.
 *
 * Each of these devices turns the reports/events it receives into HidEvents and queues
 * them in its own FIFO. The application reads them through the manager, which walks the
 * devices and fetches their events with get_next_event().
 *
 * Each bus creates a pool of its corresponding devices at startup and adds them to the
 * manager as "free" devices. When the bus finds a keyboard or a mouse, it picks a free
 * device, fills in its own fields, and claims it through the manager.
 *
 * When the keyboard or mouse goes away, the bus releases the device the same way.
 *
 * A bus does all of this from a single context, which is also the only one writing to
 * the FIFO: USB from a main loop, Bluetooth from BTstack's context, etc...  The FIFO
 * is a Tdl::SharedFifo, meaning it's safe to be fed from interrupts.
 *
 * A device keeps two copies of the keys and buttons held. The bus updates the current
 * state from each report, then queues an event for each change. get_next_event() keeps
 * the reported state, which is what it has returned so far, and drops any event from the
 * FIFO that the reported state already has.
 *
 * When the FIFO is full, the bus adds the number of changes it couldn't queue to a stale
 * count, and stops queueing until the count is back to 0; it still updates the current
 * state and adds each change to the count. Once get_next_event() has emptied the FIFO, it
 * returns the differences between the current state and the reported state as events.
 * Each time it finds no difference, it takes 1 off the count. So no key stays stuck down
 * and the events keep their order, except those found on a full queue: ups first, then downs,
 * with modifiers pressed first and released last. Motion while the device is stale is lost.
 *
 * Releasing a device clears its current state, adds the keys and buttons that were down to
 * the stale count, and marks it dead. A dead device is no longer generating new events, but
 * get_next_event() still reads it, and so returns the ups for what was down. Once it has
 * flushed everything, it frees the device, which the bus can then claim again.
 */

#include <atomic>
#include <cstdint>

#include "tdl_list.h"
#include "tdl_shared_fifo.h"

class HidManager;

/* One change on a keyboard or a mouse */
struct HidEvent {
	enum Kind : uint8_t {
		KEY,		/* press: code is a keyboard page usage */
		BUTTON,		/* press: code is the button, 1 the first */
		MOTION,		/* delta */
	};

	Kind	kind;
	union {
		/* A key or a button going down or up */
		struct {
			bool		down;
			uint16_t	code;
		} press;
		struct {
			int16_t		dx;
			int16_t		dy;
		} delta;
	};

	/* Return the event of a key going down or up */
	static inline HidEvent key(unsigned int usage, bool down)
	{
		HidEvent e;

		e.kind = KEY;
		e.press.down = down;
		e.press.code = usage;
		return e;
	}

	/* Return the event of a button going down or up */
	static inline HidEvent button(unsigned int button, bool down)
	{
		HidEvent e;

		e.kind = BUTTON;
		e.press.down = down;
		e.press.code = button;
		return e;
	}

	/* Return a motion event */
	static inline HidEvent motion(int16_t dx, int16_t dy)
	{
		HidEvent e;

		e.kind = MOTION;
		e.delta.dx = dx;
		e.delta.dy = dy;
		return e;
	}
};

/* The queue of a device's events. A keyboard report that changes all 6 keys and all 8
 * modifiers makes 20 events.
 */
#define HID_FIFO_LEN	64
typedef Tdl::SharedFifo<HidEvent, HID_FIFO_LEN> HidFifo;

class HidDevice : private Tdl::ListNode<HidDevice> {
	friend class Tdl::List<HidDevice>;
	friend class HidManager;

public:
	/* A device knows on which bus it's on (which effectively indicates which subclass
	 * of HidDevice this is, without doing RTTI). A bus finds its free devices and walks
	 * its own devices through the manager so the manager uses that to match them. The
	 * can then cast them down to its own subclass. The manager also counts the devices
	 * per bus for the sake of the little GUI badges
	 */
	enum BusType : uint8_t {
		BUS_SIM,
		BUS_USB,
		BUS_BT,
		BUS_COUNT,
	};

	/* A device can be a combination of things, so we have a bit mask. We currently
	 * support keyboard and mouse, we'll eventually add others like gamepads or
	 * media key devices. A free device has an empty mask (ROLE_NONE)
	 */
	enum Role : uint8_t {
		ROLE_NONE	= 0,
		ROLE_KEYBOARD	= 1 << 0,
		ROLE_MOUSE	= 1 << 1,
	};
	static const unsigned int ROLE_COUNT = 2;

	inline BusType	bus() const		{ return m_bus; }

	/* Filter the DEAD flag out of the roles for the outside world */
	inline uint8_t	roles() const		{ return state() & ~DEAD; }
	inline bool	live() const		{ uint8_t s = state(); return s && !(s & DEAD); }
	inline bool	dead() const		{ return state() & DEAD; }
	inline bool	is_free() const		{ return state() == ROLE_NONE; }

	/* Return the roles (ROLE_* bits) that a HID report descriptor declares, ROLE_NONE if
	 * it is neither a keyboard nor a mouse. The buses call this when a device connects,
	 * to know whether to claim a device for it and with which roles.
	 */
	static uint8_t	parse_descriptors(const uint8_t *desc, uint16_t len);

	/* The rest of the public methods is for the bus (USB, BT, ...) to call from its
	 * context, while the device is claimed
	 */

	/* Parse an input report with the device's report descriptor, and queue an event for
	 * each key, button and motion that changed. A report without any keys, like the mouse
	 * report of a combo device, leaves the keys as they were; the same goes for buttons.
	 */
	void		queue_report(const uint8_t *desc, uint16_t desc_len, const uint8_t *report,
				     uint16_t len);

	/* Queue one event synthesized by a source that isn't a HID device, such as the
	 * simulator. Return false, and change nothing, if the FIFO has no room; the caller
	 * tries again later.
	 */
	bool		queue_raw_event(const HidEvent &e);

	/* Send the LEDs set with HidManager::set_leds() to a live keyboard, if it doesn't have
	 * them yet. The bus calls this often from its context, such as from its poller, with
	 * the device's report descriptor.
	 */
	void		update_leds(const uint8_t *desc, uint16_t desc_len);

protected:
	HidDevice(BusType bus);
	virtual ~HidDevice() { }

	/* Turn a free device to a "live" one. The manager calls this when the bus claims
	 * the device, after the bus has filled in its bus-specific fields.
	 * A subclass override must call this first and can then talk to the device.
	 */
	virtual void	claim(uint8_t roles);

	/* Mark all keys and buttons as "up" and mark the device dead. This adds the keys
	 * and buttons that were down to the stale count, so get_next_event() will synthesize
	 * their up events. It will also see the dead flag and free the device once fully
	 * processed.
	 *
	 * The manager calls this when the bus releases the device, while the bus's fields
	 * are still valid. That said the device might be physically gone so you can't assume
	 * you can still talk to it at this point.
	 */
	virtual void	release();

	/* Set the current state to these keys and buttons, and queue an event for this motion
	 * and for each change. A nullptr leaves the keys or the buttons as they were.
	 * queue_report() calls this, and so can a subclass that parses its own reports.
	 */
	void		queue_state(const uint32_t *keys, const uint32_t *buttons, int16_t dx,
				    int16_t dy);

	/* Send the LEDs (HidManager::LED_* bits) as a one byte output report. report_id is the
	 * report's ID, 0 if the device has no report IDs. Return false if the send couldn't
	 * start, so that update_leds() tries again later. update_leds() calls this, from the
	 * bus's context. The default sends nothing.
	 */
	virtual bool	send_leds(uint8_t report_id, uint8_t leds)	{ return true; }

private:
	/* The keys and buttons held, one bit each: keys by keyboard page usage, button n as
	 * bit n - 1
	 */
	struct State {
		uint32_t	keys[8];
		uint32_t	buttons;
	};

	/* m_leds_sent before the first send */
	static const uint8_t LEDS_UNSENT = 0xff;

	/* A private bit in m_state that marks the device dead, next to its roles */
	static const uint8_t DEAD = 0x80;

	/* State is read with acquire semantics (and written with release) to get ordering
	 * between DEAD set in the interrupts from the BT stack vs preceding updates
	 */
	inline uint8_t	state() const		{ return m_state.load(std::memory_order_acquire); }

	/* Pop the next event into e if its role is one of roles, and free the device once it
	 * is dead and all its events are out. The manager calls this.
	 */
	bool		get_next_event(uint8_t roles, HidEvent *e);

	/* Internal helpers */
	static bool	next_change(const State &from, const State &to, HidEvent *e);
	static bool	apply(State *s, const HidEvent &e);
	void		load_current(State *s) const;

	HidFifo		m_fifo;

	/* The current state, and the stale count: the number of changes to it that the bus
	 * didn't queue. It can be more than the changes still to return, never fewer. Only
	 * the bus changes the current state and adds to the count, and only get_next_event()
	 * takes off it.
	 */
	std::atomic<uint32_t> m_current_keys[8];
	std::atomic<uint32_t> m_current_buttons;
	std::atomic<uint32_t> m_stale;

	/* The reported state. Only get_next_event() uses it. */
	State		m_reported;

	BusType		m_bus;
	/* The roles and the DEAD bit. claim() and release() change it, then get_next_event()
	 * frees a dead device.
	 */
	std::atomic<uint8_t> m_state;

	/* The LEDs last sent. Only the bus uses it. */
	uint8_t		m_leds_sent;
};

#endif /* __HID_DEVICE_H */
