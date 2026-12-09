/*
 * The HID devices of all the buses (hid_manager.h)
 */
#include "tdl_common.h"

#include "hid_manager.h"
#include "events.h"

Tdl::List<HidDevice> HidManager::s_devs;
std::atomic<uint8_t> HidManager::s_count[HidDevice::BUS_COUNT][HidDevice::ROLE_COUNT];
std::atomic<bool> HidManager::s_changed;
std::atomic<uint8_t> HidManager::s_leds;
Tdl::EventEmitter *HidManager::s_emitter;

/* Tell about the devices claimed or released since the last poll */
class HidManagerPoller : public Tdl::Poller {
protected:
	void poll()
	{
		if (HidManager::s_changed.exchange(false, std::memory_order_acquire))
			HidManager::s_emitter->emit(HID_EV_DEVICES);
	}
};

void HidManager::init(Tdl::PollLoop *loop)
{
	s_emitter = new Tdl::EventEmitter();
	(new HidManagerPoller())->attach(loop);
}

void HidManager::set_event_target(Tdl::EventReceiver *target)
{
	if (s_emitter)
		s_emitter->set_target(target);
}

void HidManager::add_free(HidDevice *dev)
{
	TDL_ASSERT(dev->is_free());
	s_devs.add_tail(dev);
}

HidDevice *HidManager::find_free(HidDevice::BusType bus)
{
	for (HidDevice *d = next(bus); d; d = next(bus, d))
		if (d->is_free())
			return d;
	return nullptr;
}

void HidManager::claim(HidDevice *dev, uint8_t roles)
{
	TDL_ASSERT(dev->is_free() && roles != HidDevice::ROLE_NONE);
	dev->claim(roles);
	add_counts(dev->bus(), roles, 1);
}

void HidManager::release(HidDevice *dev)
{
	uint8_t roles = dev->roles();

	if (!dev->live())
		return;
	dev->release();
	add_counts(dev->bus(), roles, -1);
}

HidDevice *HidManager::next(HidDevice::BusType bus, HidDevice *after)
{
	for (HidDevice *d = after ? s_devs.next(after) : s_devs.head(); d; d = s_devs.next(d))
		if (d->bus() == bus)
			return d;
	return nullptr;
}

unsigned int HidManager::count(HidDevice::BusType bus, HidDevice::Role role)
{
	for (unsigned int t = 0; t < HidDevice::ROLE_COUNT; t++)
		if (role == 1u << t)
			return s_count[bus][t].load(std::memory_order_relaxed);
	return 0;
}

bool HidManager::get_next_event(uint8_t roles, HidEvent *e)
{
	for (HidDevice &d : s_devs)
		if (d.get_next_event(roles, e))
			return true;
	return false;
}

void HidManager::set_leds(uint8_t leds)
{
	s_leds.store(leds, std::memory_order_relaxed);
}

/* Add delta to the count of each role in roles. Only a bus's own context claims and releases
 * its devices, so each bus's counts have a single writer.
 */
void HidManager::add_counts(HidDevice::BusType bus, uint8_t roles, int delta)
{
	for (unsigned int t = 0; t < HidDevice::ROLE_COUNT; t++)
		if (roles & (1u << t))
			s_count[bus][t].fetch_add(delta, std::memory_order_relaxed);
	s_changed.store(true, std::memory_order_release);
}
