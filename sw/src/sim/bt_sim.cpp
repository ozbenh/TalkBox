/*
 * Bluetooth in the simulator: a scripted fake of five devices, none of
 * them paired at start.
 *
 * - A keyboard (classic), found 1 s into a scan. Pairing asks for a
 *   passkey, which "gets typed" after a few seconds.
 * - A mouse (LE, random address), found at 2 s, its name only at 3.5 s.
 *   Pairing just works. Once paired, it disconnects after 20 s, then
 *   connects again 10 s later, and so on, as if it went to sleep.
 * - A keyboard and mouse combo (LE, public address), found at 3 s. The
 *   first pairing fails, the next ones work.
 * - A trackpad (LE, random address), found at 4 s. Pairing just works.
 * - A numeric keypad (classic), found at 5 s. Pairing asks for a passkey.
 *
 * With five devices, the lists are longer than the display.
 *
 * A scan finds the devices that aren't paired. A device is connected
 * when its pairing is done. Turned off, every device disconnects; turned
 * on, the remembered ones connect again at once. Disconnecting one keeps
 * it off until Connect, which connects it after CONNECT_MS, except the
 * keypad, which never answers: it stops connecting after CONNECT_FAIL_MS,
 * as a Classic device that is off. Nothing is remembered from one run to
 * the next but whether Bluetooth is on.
 *
 * A connected device has a HID device in the manager (fake_hid.h), of the
 * roles of its kind, taken from a pool as the real Bluetooth does.
 */
#include <cstdint>
#include <cstring>

#include "tdl_common.h"

#include "events.h"
#include "bt.h"
#include "hid_manager.h"
#include "fake_hid.h"

/* The script's times, in ms */
#define PAIR_CONNECT_MS		800
#define PAIR_AUTH_MS		700
#define PAIR_TYPING_MS		5000

#define CONNECT_MS		1500
#define CONNECT_FAIL_MS		5000

#define FAKE_PASSKEY		123456

/* The most connected keyboards and mice */
#define BT_HID_DEVICES		4

/* Events waiting for the next poll */
#define EVENT_QUEUE_LEN		16

struct FakeDevice {
	Bt::Device	dev;		/* with its name */
	uint32_t	found_ms;	/* found this long into a scan */
	uint32_t	name_ms;	/* its name arrives then, 0 with it */
	bool		passkey;	/* pairing asks for a passkey */
	unsigned int	fails;		/* pairings left to fail */
	uint32_t	up_ms;		/* connected this long, 0 for always */
	uint32_t	down_ms;	/* then disconnected this long */
	Tdl::TimeStamp	toggle;		/* when it next connects or disconnects */
	FakeHidDevice *	hid;		/* connected: its HID device */
	bool		no_answer;	/* Connect never connects it */
};

static FakeDevice s_fakes[] = {
	{ { { { 0x00, 0x1b, 0xdc, 0x10, 0x20, 0x30 }, Bt::ADDR_CLASSIC },
	    "Fake Keyboard", Bt::KIND_KEYBOARD, false, false, -52 },
	  1000, 0, true, 0, 0, 0, {} },
	{ { { { 0xc4, 0x5a, 0x10, 0x40, 0x50, 0x60 }, Bt::ADDR_LE_RANDOM },
	    "Fake Mouse", Bt::KIND_MOUSE, false, false, -64 },
	  2000, 3500, false, 0, 20000, 10000, {} },
	{ { { { 0x00, 0x1b, 0xdc, 0x70, 0x80, 0x90 }, Bt::ADDR_LE_PUBLIC },
	    "Fake Combo", Bt::KIND_COMBO, false, false, -71 },
	  3000, 0, false, 1, 0, 0, {} },
	{ { { { 0xd2, 0x7e, 0x31, 0xa0, 0xb0, 0xc0 }, Bt::ADDR_LE_RANDOM },
	    "Fake Trackpad", Bt::KIND_MOUSE, false, false, -58 },
	  4000, 0, false, 0, 0, 0, {} },
	{ { { { 0x00, 0x1b, 0xdc, 0xd0, 0xe0, 0xf0 }, Bt::ADDR_CLASSIC },
	    "Fake Keypad", Bt::KIND_KEYBOARD, false, false, -80 },
	  5000, 0, true, 0, 0, 0, {}, nullptr, true },
};

#define FAKE_COUNT	(sizeof(s_fakes) / sizeof(s_fakes[0]))

static bool same_addr(const Bt::Address *a, const Bt::Address *b)
{
	return a->type == b->type && !memcmp(a->bytes, b->bytes, sizeof(a->bytes));
}

class FakeBt : public Tdl::Poller {
public:
	FakeBt() : m_on(true), m_known_count(0), m_found_count(0), m_scanning(false),
		   m_pair_state(Bt::PAIR_IDLE), m_pair_fake(nullptr),
		   m_pair_error(""), m_ev_head(0), m_ev_count(0) { }

	Tdl::EventEmitter	m_emitter;
	Tdl::KVStore *		m_settings;
	bool			m_on;

	Bt::Device		m_known[Bt::KNOWN_MAX];
	bool			m_kept_off[Bt::KNOWN_MAX];	/* after Bt::disconnect() */
	Tdl::TimeStamp		m_connect_end[Bt::KNOWN_MAX];	/* when connecting ends */
	unsigned int		m_known_count;

	Bt::Device		m_found[Bt::FOUND_MAX];
	FakeDevice *		m_found_fake[Bt::FOUND_MAX];
	unsigned int		m_found_count;
	bool			m_scanning;
	Tdl::TimeStamp		m_scan_start;

	Bt::PairState		m_pair_state;
	FakeDevice *		m_pair_fake;
	Tdl::TimeStamp		m_pair_step;	/* when the next step is due */
	const char *		m_pair_error;

	void queue(uint32_t type, unsigned int data = 0)
	{
		if (m_ev_count == EVENT_QUEUE_LEN)
			return;
		m_ev_type[(m_ev_head + m_ev_count) % EVENT_QUEUE_LEN] = type;
		m_ev_data[(m_ev_head + m_ev_count) % EVENT_QUEUE_LEN] = data;
		m_ev_count++;
	}

	int known_index(const Bt::Address *addr) const
	{
		for (unsigned int i = 0; i < m_known_count; i++)
			if (same_addr(&m_known[i].addr, addr))
				return i;
		return -1;
	}

	int found_index(const Bt::Address *addr) const
	{
		for (unsigned int i = 0; i < m_found_count; i++)
			if (same_addr(&m_found[i].addr, addr))
				return i;
		return -1;
	}

	void set_found_paired(const Bt::Address *addr, bool paired)
	{
		int i = found_index(addr);

		if (i >= 0 && m_found[i].paired != paired) {
			m_found[i].paired = paired;
			queue(BT_EV_FOUND_UPDATE, i);
		}
	}

	void stop_scan(bool done)
	{
		if (!m_scanning)
			return;
		m_scanning = false;
		if (done)
			queue(BT_EV_SCAN_DONE);
	}

	void set_pair_state(Bt::PairState state)
	{
		m_pair_state = state;
		queue(BT_EV_PAIR);
	}

	void pair_fail(const char *error)
	{
		m_pair_error = error;
		set_pair_state(Bt::PAIR_FAILED);
	}

	/* Claim a HID device for a fake that connected, or release the one of a fake that
	 * disconnected
	 */
	void set_hid(FakeDevice *f, bool connected)
	{
		uint8_t roles = HidDevice::ROLE_NONE;

		if (!connected) {
			if (f->hid)
				HidManager::release(f->hid);
			f->hid = nullptr;
			return;
		}
		switch (f->dev.kind) {
		case Bt::KIND_KEYBOARD:
			roles = HidDevice::ROLE_KEYBOARD;
			break;
		case Bt::KIND_MOUSE:
			roles = HidDevice::ROLE_MOUSE;
			break;
		case Bt::KIND_COMBO:
			roles = HidDevice::ROLE_KEYBOARD | HidDevice::ROLE_MOUSE;
			break;
		default:
			break;
		}
		if (f->hid || !roles)
			return;
		f->hid = static_cast<FakeHidDevice *>(HidManager::find_free(HidDevice::BUS_BT));
		if (!f->hid)
			return;
		f->hid->name = f->dev.name;
		HidManager::claim(f->hid, roles);
	}

	FakeDevice *fake(const Bt::Address *addr)
	{
		for (unsigned int i = 0; i < FAKE_COUNT; i++)
			if (same_addr(&s_fakes[i].dev.addr, addr))
				return &s_fakes[i];
		return nullptr;
	}

	void pair_done()
	{
		Bt::Device dev = m_pair_fake->dev;

		if (known_index(&dev.addr) < 0) {
			if (m_known_count == Bt::KNOWN_MAX) {
				pair_fail("No room for more devices");
				return;
			}
			dev.paired = true;
			dev.connected = true;
			dev.rssi = 0;
			m_kept_off[m_known_count] = false;
			m_known[m_known_count++] = dev;
			m_pair_fake->toggle = Tdl::TimeStamp::timeout_ms(m_pair_fake->up_ms);
			set_hid(m_pair_fake, true);
			queue(BT_EV_KNOWN);
			queue(BT_EV_CONNECTION);
		}
		set_found_paired(&dev.addr, true);
		set_pair_state(Bt::PAIR_DONE);
	}

	/* Note remembered device i connected or not, and claim or release its HID device */
	void set_connected(unsigned int i, bool connected)
	{
		Bt::Device *d = &m_known[i];
		FakeDevice *f = fake(&d->addr);

		d->connected = connected;
		d->connecting = false;
		if (f) {
			f->toggle = Tdl::TimeStamp::timeout_ms(connected ? f->up_ms : f->down_ms);
			set_hid(f, connected);
		}
		queue(BT_EV_CONNECTION);
	}

	/* Connect or disconnect every remembered device, when Bluetooth is turned on or off:
	 * not those kept off
	 */
	void connect_all(bool connected)
	{
		for (unsigned int i = 0; i < m_known_count; i++) {
			Bt::Device *d = &m_known[i];
			FakeDevice *f = fake(&d->addr);

			if (!connected && d->connecting) {
				d->connecting = false;
				queue(BT_EV_CONNECTION);
			}
			if (d->connected == connected || (connected && m_kept_off[i]))
				continue;
			d->connected = connected;
			if (f) {
				f->toggle = Tdl::TimeStamp::timeout_ms(f->up_ms);
				set_hid(f, connected);
			}
			queue(BT_EV_CONNECTION);
		}
	}

	/* Remembered devices that come and go, unless kept off, and Connect's end */
	void connection_step()
	{
		if (!m_on)
			return;
		for (unsigned int i = 0; i < m_known_count; i++) {
			Bt::Device *d = &m_known[i];
			FakeDevice *f = fake(&d->addr);

			if (d->connecting && m_connect_end[i].reached()) {
				if (f && f->no_answer) {
					d->connecting = false;
					queue(BT_EV_CONNECTION);
				} else {
					set_connected(i, true);
				}
			}
			if (!m_kept_off[i] && f && f->up_ms && f->toggle.reached())
				set_connected(i, !d->connected);
		}
	}

	void scan_step()
	{
		uint64_t t = Tdl::TimeStamp::now().get_ms() - m_scan_start.get_ms();

		/* Names arriving late */
		for (unsigned int i = 0; i < m_found_count; i++) {
			FakeDevice *f = m_found_fake[i];

			if (!m_found[i].name[0] && t >= f->name_ms) {
				strcpy(m_found[i].name, f->dev.name);
				queue(BT_EV_FOUND_UPDATE, i);
			}
		}

		/* New devices: those not paired, not found yet */
		for (unsigned int i = 0; i < FAKE_COUNT && m_scanning; i++) {
			FakeDevice *f = &s_fakes[i];

			if (t < f->found_ms || known_index(&f->dev.addr) >= 0 ||
			    found_index(&f->dev.addr) >= 0)
				continue;
			if (m_found_count == Bt::FOUND_MAX) {
				stop_scan(true);
				break;
			}
			m_found[m_found_count] = f->dev;
			if (t < f->name_ms)
				m_found[m_found_count].name[0] = 0;
			m_found_fake[m_found_count] = f;
			queue(BT_EV_FOUND_NEW, m_found_count);
			m_found_count++;
		}
	}

	void pair_step()
	{
		if (!m_pair_step.reached())
			return;
		switch (m_pair_state) {
		case Bt::PAIR_CONNECTING:
			m_pair_step = Tdl::TimeStamp::timeout_ms(PAIR_AUTH_MS);
			set_pair_state(Bt::PAIR_AUTHENTICATING);
			break;
		case Bt::PAIR_AUTHENTICATING:
			if (m_pair_fake->fails) {
				m_pair_fake->fails--;
				pair_fail("Authentication failed");
			} else if (m_pair_fake->passkey) {
				m_pair_step = Tdl::TimeStamp::timeout_ms(PAIR_TYPING_MS);
				set_pair_state(Bt::PAIR_PASSKEY);
			} else {
				pair_done();
			}
			break;
		case Bt::PAIR_PASSKEY:
			pair_done();
			break;
		default:
			break;
		}
	}

	bool pairing() const
	{
		return m_pair_state == Bt::PAIR_CONNECTING ||
		       m_pair_state == Bt::PAIR_AUTHENTICATING ||
		       m_pair_state == Bt::PAIR_PASSKEY;
	}

protected:
	void poll()
	{
		for (unsigned int i = 0; i < FAKE_COUNT; i++)
			if (s_fakes[i].hid)
				s_fakes[i].hid->update();
		connection_step();
		if (m_scanning)
			scan_step();
		if (pairing())
			pair_step();

		/* Last: a receiver may call us back */
		while (m_ev_count) {
			uint32_t type = m_ev_type[m_ev_head];
			uint32_t data = m_ev_data[m_ev_head];

			m_ev_head = (m_ev_head + 1) % EVENT_QUEUE_LEN;
			m_ev_count--;
			m_emitter.emit(type, data);
		}
	}

private:
	uint32_t		m_ev_type[EVENT_QUEUE_LEN];
	unsigned int		m_ev_data[EVENT_QUEUE_LEN];
	unsigned int		m_ev_head;
	unsigned int		m_ev_count;
};

static FakeBt *s_bt;

bool Bt::init(Tdl::PollLoop *loop, Tdl::KVStore *settings)
{
	uint8_t b;

	if (!s_bt) {
		s_bt = new FakeBt();
		s_bt->m_settings = settings;
		if (settings->valid() && settings->get(SETTING_ON, &b, 1) == 1)
			s_bt->m_on = b;
		s_bt->attach(loop);
		for (unsigned int i = 0; i < BT_HID_DEVICES; i++)
			HidManager::add_free(new FakeHidDevice(HidDevice::BUS_BT));
	}
	return true;
}

void Bt::set_event_target(Tdl::EventReceiver *target)
{
	if (s_bt)
		s_bt->m_emitter.set_target(target);
}

void Bt::set_enabled(bool on)
{
	if (!s_bt || on == s_bt->m_on)
		return;

	uint8_t b = on;

	if (s_bt->m_settings->valid())
		s_bt->m_settings->set(SETTING_ON, &b, 1);
	s_bt->m_on = on;
	if (!on) {
		s_bt->stop_scan(false);
		pair_stop();
	}
	s_bt->connect_all(on);
}

/* The fake has no radio to pace */
void Bt::set_pace(Pace pace)
{
}

bool Bt::enabled()
{
	return s_bt && s_bt->m_on;
}

/* The fake's address */
bool Bt::address(uint8_t addr[6])
{
	static const uint8_t FAKE[6] = { 0x00, 0x1b, 0xdc, 0x00, 0x00, 0x01 };

	if (!s_bt)
		return false;
	memcpy(addr, FAKE, 6);
	return true;
}

bool Bt::busy()
{
	return s_bt && (s_bt->m_scanning || s_bt->pairing());
}

unsigned int Bt::known_count()
{
	return s_bt ? s_bt->m_known_count : 0;
}

const Bt::Device *Bt::known_info(unsigned int i)
{
	if (!s_bt || i >= s_bt->m_known_count)
		return nullptr;
	return &s_bt->m_known[i];
}

void Bt::forget(const Address *addr)
{
	int i = s_bt ? s_bt->known_index(addr) : -1;

	if (i < 0)
		return;

	/* addr may point into the list, which is about to move */
	Address gone = *addr;
	bool connected = s_bt->m_known[i].connected;

	if (FakeDevice *f = s_bt->fake(&gone))
		s_bt->set_hid(f, false);
	memmove(&s_bt->m_known[i], &s_bt->m_known[i + 1],
		(s_bt->m_known_count - i - 1) * sizeof(Device));
	memmove(&s_bt->m_kept_off[i], &s_bt->m_kept_off[i + 1],
		(s_bt->m_known_count - i - 1) * sizeof(bool));
	for (unsigned int j = i; j + 1 < s_bt->m_known_count; j++)
		s_bt->m_connect_end[j] = s_bt->m_connect_end[j + 1];
	s_bt->m_known_count--;
	s_bt->set_found_paired(&gone, false);
	s_bt->queue(BT_EV_KNOWN);
	if (connected)
		s_bt->queue(BT_EV_CONNECTION);
}

void Bt::connect(const Address *addr)
{
	int i = s_bt ? s_bt->known_index(addr) : -1;

	if (i < 0 || s_bt->m_known[i].connected || s_bt->m_known[i].connecting)
		return;
	s_bt->m_kept_off[i] = false;
	if (!s_bt->m_on)
		return;

	FakeDevice *f = s_bt->fake(addr);

	s_bt->m_known[i].connecting = true;
	s_bt->m_connect_end[i] = Tdl::TimeStamp::timeout_ms(f && f->no_answer ? CONNECT_FAIL_MS :
								  CONNECT_MS);
	s_bt->queue(BT_EV_CONNECTION);
}

void Bt::disconnect(const Address *addr)
{
	int i = s_bt ? s_bt->known_index(addr) : -1;

	if (i < 0)
		return;
	s_bt->m_kept_off[i] = true;
	if (s_bt->m_known[i].connected) {
		s_bt->set_connected(i, false);
	} else if (s_bt->m_known[i].connecting) {
		s_bt->m_known[i].connecting = false;
		s_bt->queue(BT_EV_CONNECTION);
	}
}

void Bt::scan_start()
{
	if (!s_bt || !s_bt->m_on)
		return;
	s_bt->m_found_count = 0;
	s_bt->m_scanning = true;
	s_bt->m_scan_start = Tdl::TimeStamp::now();
}

void Bt::scan_stop()
{
	if (s_bt)
		s_bt->stop_scan(false);
}

bool Bt::scanning()
{
	return s_bt && s_bt->m_scanning;
}

unsigned int Bt::found_count()
{
	return s_bt ? s_bt->m_found_count : 0;
}

const Bt::Device *Bt::found_info(unsigned int i)
{
	if (!s_bt || i >= s_bt->m_found_count)
		return nullptr;
	return &s_bt->m_found[i];
}

void Bt::pair_start(const Address *addr)
{
	if (!s_bt || !s_bt->m_on || s_bt->pairing())
		return;
	/* As on a real controller, no scanning while pairing */
	s_bt->stop_scan(true);
	s_bt->m_pair_error = "";
	s_bt->m_pair_fake = nullptr;
	for (unsigned int i = 0; i < FAKE_COUNT; i++)
		if (same_addr(&s_fakes[i].dev.addr, addr))
			s_bt->m_pair_fake = &s_fakes[i];
	if (!s_bt->m_pair_fake) {
		s_bt->pair_fail("Device not found");
		return;
	}
	s_bt->m_pair_step = Tdl::TimeStamp::timeout_ms(PAIR_CONNECT_MS);
	s_bt->set_pair_state(PAIR_CONNECTING);
}

void Bt::pair_stop()
{
	if (!s_bt || s_bt->m_pair_state == PAIR_IDLE)
		return;
	if (s_bt->pairing()) {
		s_bt->set_pair_state(PAIR_CANCELLED);
	} else {
		s_bt->m_pair_error = "";
		s_bt->set_pair_state(PAIR_IDLE);
	}
}

Bt::PairState Bt::pair_state()
{
	return s_bt ? s_bt->m_pair_state : PAIR_IDLE;
}

uint32_t Bt::pair_passkey()
{
	return s_bt && s_bt->m_pair_state == PAIR_PASSKEY ? FAKE_PASSKEY : 0;
}

const char *Bt::pair_error()
{
	return s_bt ? s_bt->m_pair_error : "";
}
