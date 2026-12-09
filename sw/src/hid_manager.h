#ifndef __HID_MANAGER_H
#define __HID_MANAGER_H

/*
 * The HID Manager maintains the list of all HID devices (hid_device.h), on every bus, and
 * the application's interface to them.
 *
 * At startup, each bus creates its devices and adds them with add_free(). The list never
 * changes after that, so any context can walk it. When a bus finds a keyboard or a mouse, it
 * gets a free device with find_free(), fills in its own fields, and calls claim(). When the
 * keyboard or mouse goes away, it calls release(). A bus does all of this from its own
 * context: USB from core 0's loop, Bluetooth from BTstack's which can (is) interrupts.
 *
 * The manager also counts the live devices of each bus and role, for the sake of the UI
 * in the main screen.
 *
 * The application (hid2adb) reads the events, sets the LEDs and watches for changes from
 * the main loop, without knowing about the individual devices.
 */

#include <atomic>
#include <cstdint>

#include "tdl_list.h"
#include "tdl_poll.h"
#include "tdl_event.h"

#include "hid_device.h"

class HidManager {
	friend class HidManagerPoller;

public:
	/* Start the poller that sends HID_EV_DEVICES (events.h) on loop. At startup, from the
	 * application.
	 */
	static void		init(Tdl::PollLoop *loop);

	/* Send HID_EV_DEVICES to target, nullptr for nowhere, from the poller, after a device
	 * was claimed or released. The receiver reads count() again.
	 */
	static void		set_event_target(Tdl::EventReceiver *target);

	/* Add a device at startup. It stays free until a bus claims it. */
	static void		add_free(HidDevice *dev);

	/* Return a free device of this bus, or nullptr if they are all in use. The device
	 * stays free until claim(). Only the bus's own context claims its devices, so nothing
	 * can take it in between.
	 */
	static HidDevice *	find_free(HidDevice::BusType bus);

	/* Make a free device "live" with these roles, once its bus has filled in its fields.
	 * This calls the device's claim(). From the bus's context.
	 */
	static void		claim(HidDevice *dev, uint8_t roles);

	/* Release a device whose underlying BT or USB device went away. This calls the device's
	 * release(), which marks it dead. The device becomes free once get_next_event() has
	 * returned the ups for what was still down, and find_free() skips it until then. Called
	 * From the bus's context, before the bus clears its fields. Releasing a device that isn't
	 * live does nothing.
	 */
	static void		release(HidDevice *dev);

	/* Return the next device of a bus, live, dead or free: the first one when after is nullptr,
	 * else the one following after; nullptr past the last one. Any context.
	 */
	static HidDevice *	next(HidDevice::BusType bus, HidDevice *after = nullptr);

	/* Return how many live devices of a bus have this role. A combo device counts as both
	 * a keyboard and a mouse. Any context. Typically used by the GUI.
	 */
	static unsigned int	count(HidDevice::BusType bus, HidDevice::Role role);

	/* For the application (main loop) */

	/* Pop the next event from a device corresponding to the roles mask passed as an argument.
	 * IE. Only return keyboard keys if only ROLE_KEYBOARD is set or only return mouse buttons
	 * and motion if only ROLE_MOUSE is set...  This is necessary as the consumer may not have
	 * available queue space for some of the ADB devices.
	 * Each device's events stay in order (Unless the queue overflow, see HidDevice and stale
	 * state handling): If a device's next event is of another role than what is specified (some
	 * combo devices can have multiple roles), that device is skipped for now.
	 * Dead devices are read too until no more pending keys or button "ups" are there. This
	 * function then frees them.
	 *
	 * Return false if there is no pending event matching the roles.
	 */
	static bool		get_next_event(uint8_t roles, HidEvent *e);

	/* The keyboard LEDs, in the bit order of HID's boot keyboard report */
	enum : uint8_t {
		LED_NUM		= 1 << 0,
		LED_CAPS	= 1 << 1,
		LED_SCROLL	= 1 << 2,
	};

	/* Set the LEDs (LED_* bits) of all the keyboards. This only keeps them: each bus sends
	 * them to its live keyboards from its own context, and to the keyboards it claims
	 * later (HidDevice::update_leds()).
	 */
	static void		set_leds(uint8_t leds);

	/* Return the LEDs last set with set_leds(). Any context. */
	static inline uint8_t	leds()			{ return s_leds.load(std::memory_order_relaxed); }

private:
	static Tdl::List<HidDevice> s_devs;
	static std::atomic<uint8_t> s_count[HidDevice::BUS_COUNT][HidDevice::ROLE_COUNT];
	static std::atomic<bool> s_changed;
	static std::atomic<uint8_t> s_leds;
	static Tdl::EventEmitter *s_emitter;

	static void		add_counts(HidDevice::BusType bus, uint8_t roles, int delta);
};

#endif /* __HID_MANAGER_H */
