/*
 * Bluetooth on the Pico: bt.h's functions, the lock, the poll loop's side,
 * and BTstack's HCI events (bt_pico.h)
 */
#include "pico/rand.h"
#include "events.h"

#include "bt_pico.h"
#include "init.h"

/* Our class of device: a computer (major class 1), desktop (minor 1) */
#define COD_HOST		0x000104

/* Room for the HID descriptors of the connected devices, one store for
 * Classic (hid_host) and one for LE (hids_host)
 */
#define HID_DESC_STORAGE	1024

/* The most connected keyboards and mice */
#define BT_HID_DEVICES		4

/* The LE reconnect scan listens for 30 ms every 1.28 s, in units of 0.625 ms: a device
 * that wakes up usually advertises every 20 to 30 ms, so a 30 ms window still finds it
 * within about a second. BTstack's default, 30 ms every 60 ms, holds the radio half
 * the time while a remembered device is away, and Wi-Fi then misses most of the frames
 * that the access point sends us.
 */
#define LE_CONN_SCAN_INTERVAL	0x0800
#define LE_CONN_SCAN_WINDOW	0x0030

/* The LE connection's latency and supervision timeout (720 ms, in units of 10 ms),
 * BTstack's defaults, at every pace
 */
#define LE_CONN_LATENCY		4
#define LE_CONN_TIMEOUT		0x0048

namespace BtPico {

/* Each pace's LE connection interval, in units of 1.25 ms: what the box asks for when
 * it connects, and the shortest it lets a device ask for. With Wi-Fi on, a device that
 * asks for 7.5 ms takes the radio from Wi-Fi every 7.5 ms, even when idle, and the box
 * misses most broadcasts, AARP and NBP among them, which nobody sends again. So only
 * PACE_FAST, for when Wi-Fi is off, lets a device go below 15 ms.
 *
 * And its Classic sniff interval, the same times in units of 0.625 ms, for a link that
 * is active. A Classic device can pick its own: a Magic Mouse 2 goes to sniff mode at
 * 11.25 ms by itself, and costs Wi-Fi about 3.5 times what an LE mouse at 15 to 30 ms
 * does.
 */
struct PaceIntervals {
	uint16_t	min;
	uint16_t	max;
	uint16_t	floor;
	uint16_t	sniff_min;
	uint16_t	sniff_max;
	const char *	name;
};

static const PaceIntervals PACES[] = {
	{ 0x0006, 0x000c, 0x0006, 0x000c, 0x0018, "fast, 7.5 to 15 ms" },	/* PACE_FAST */
	{ 0x000c, 0x0018, 0x000c, 0x0018, 0x0030, "balanced, 15 to 30 ms" }, /* PACE_BALANCED */
	{ 0x0018, 0x0028, 0x000c, 0x0030, 0x0050, "slow, 30 to 50 ms" },	/* PACE_SLOW */
};

/* In sniff mode, the device and the box listen for 4 slots at each meeting, and go
 * back to sleep after 1 slot without traffic
 */
#define SNIFF_ATTEMPT		4
#define SNIFF_TIMEOUT		1

/* A Classic link's modes, in HCI_EVENT_MODE_CHANGE */
#define LINK_MODE_SNIFF		2

static Bt::Pace s_pace = Bt::PACE_BALANCED;

/* BTstack answers the devices' own requests from this range. It keeps BTstack's
 * defaults, except for the shortest interval, which is the pace's floor.
 */
static le_connection_parameter_range_t s_range = {
	.le_conn_interval_min = 0x000c,
	.le_conn_interval_max = 3200,
	.le_conn_latency_min = 0,
	.le_conn_latency_max = 500,
	.le_supervision_timeout_min = 10,
	.le_supervision_timeout_max = 3200,
};

/* The poll loop's copy of the units' state: what bt.h's functions return. Only used from
 * the main loop.
 */
struct BtView {
	Bt::Device		known[Bt::KNOWN_MAX];
	unsigned int		known_count;
	Bt::Device		found[Bt::FOUND_MAX];
	unsigned int		found_count;
	bool			scanning;
	Bt::PairState		pair_state;
	uint32_t		pair_passkey;
	const char *		pair_error;
};

static BtView s_view;

bool g_on = true;

static Tdl::KVStore *s_settings;

static uint8_t s_hid_desc[HID_DESC_STORAGE];
static uint8_t s_hids_desc[HID_DESC_STORAGE];

static btstack_packet_callback_registration_t s_hci_cb;
static btstack_packet_callback_registration_t s_sm_cb;

/* For the main loop, before touching the units or calling BTstack */
static void lock()
{
	async_context_acquire_lock_blocking(cyw43_arch_async_context());
}

static void unlock()
{
	async_context_release_lock(cyw43_arch_async_context());
}

/* Give BTstack the reconnect scan and the pace's intervals, for the connections to
 * come and the devices' requests, and ask each connected device to move to the pace:
 * an LE device to its intervals, a Classic device whose link is active to its sniff
 * intervals. Called with the lock held.
 */
static hci_con_handle_t link_handle(const Known *k);

static void apply_pace()
{
	const PaceIntervals *p = &PACES[s_pace];

	s_range.le_conn_interval_min = p->floor;
	gap_set_connection_parameters(LE_CONN_SCAN_INTERVAL, LE_CONN_SCAN_WINDOW, p->min, p->max,
				      LE_CONN_LATENCY, LE_CONN_TIMEOUT, 0, 0);
	gap_set_connection_parameter_range(&s_range);
	for (Known &k : g_known) {
		if (!is_le(&k.dev.addr) || k.handle == HCI_CON_HANDLE_INVALID)
			continue;

		int err = gap_update_connection_parameters(k.handle, p->min, p->max,
							   LE_CONN_LATENCY, LE_CONN_TIMEOUT);

		if (err)
			tlog_info(LogSub_Bt, "pace: %s refused it (%d)", addr_str(&k.dev.addr), err);
	}
	for (Known &k : g_known)
		if (!is_le(&k.dev.addr) && k.dev.connected)
			pace_sniff(&k);
}

/* BTstack's Classic connection filter: refuse a remembered device kept off
 * (Bt::disconnect()) when it calls, before its link is up. Called with the lock held.
 */
static int classic_accept(bd_addr_t addr, hci_link_type_t link_type)
{
	Known *k = g_known.find_classic(addr);

	if (k && k->kept_off) {
		trace("connection from %s refused: kept off", bd_addr_to_str(addr));
		return 0;
	}
	return 1;
}

/* Return a remembered device's link, Classic or LE, or HCI_CON_HANDLE_INVALID */
static hci_con_handle_t link_handle(const Known *k)
{
	if (is_le(&k->dev.addr))
		return k->handle;

	hci_connection_t *c = hci_connection_for_bd_addr_and_type(k->dev.addr.bytes,
								 BD_ADDR_TYPE_ACL);

	return c ? c->con_handle : HCI_CON_HANDLE_INVALID;
}

/* Drop a remembered device's link, Classic or LE. The disconnection's events clean up
 * after it, as when it goes away by itself.
 */
static void drop_link(Known *k)
{
	hci_con_handle_t handle = link_handle(k);

	if (handle != HCI_CON_HANDLE_INVALID)
		gap_disconnect(handle);
}

/* Ask a connected Classic device for sniff mode at the pace's intervals, if its link is
 * active. A link in sniff mode is left as it is: the device chose it, or took the
 * pace's, and taking it out to ask again stalled a Magic Mouse 2 that was still being
 * set up.
 */
void pace_sniff(Known *k)
{
	const PaceIntervals *p = &PACES[s_pace];
	hci_con_handle_t handle = link_handle(k);
	uint8_t err;

	if (k->mode == LINK_MODE_SNIFF || handle == HCI_CON_HANDLE_INVALID)
		return;
	err = gap_sniff_mode_enter(handle, p->sniff_min, p->sniff_max, SNIFF_ATTEMPT,
				   SNIFF_TIMEOUT);
	if (err)
		tlog_info(LogSub_Bt, "pace: sniff mode for %s: error %02x", addr_str(&k->dev.addr),
			  err);
}

/* HCI_EVENT_MODE_CHANGE: a Classic link went into sniff mode or back to active. Keep
 * the mode for pace_sniff(). A device that leaves sniff mode by itself is left to come
 * back by itself.
 */
static void mode_change(const uint8_t *packet)
{
	hci_con_handle_t handle = hci_event_mode_change_get_handle(packet);
	uint8_t status = hci_event_mode_change_get_status(packet);
	uint8_t mode = hci_event_mode_change_get_mode(packet);

	tlog_info(LogSub_Bt, "mode: handle %04x, status %02x, mode %u, interval %u", handle,
		  status, mode, hci_event_mode_change_get_interval(packet));

	hci_connection_t *c = hci_connection_for_handle(handle);
	Known *k = c ? g_known.find_classic(c->address) : nullptr;

	if (k && status == ERROR_CODE_SUCCESS)
		k->mode = mode;
}

/*
 * Small helpers
 */

bool same_addr(const Bt::Address *a, const Bt::Address *b)
{
	return a->type == b->type && !memcmp(a->bytes, b->bytes, sizeof(a->bytes));
}

bool is_le(const Bt::Address *addr)
{
	return addr->type != Bt::ADDR_CLASSIC;
}

/* BTstack's LE address type for ours */
bd_addr_type_t le_addr_type(const Bt::Address *addr)
{
	return addr->type == Bt::ADDR_LE_RANDOM ? BD_ADDR_TYPE_LE_RANDOM :
						  BD_ADDR_TYPE_LE_PUBLIC;
}

/* Our LE address type for BTstack's. With address resolution, BTstack
 * gives the identity address of a bonded device that uses private
 * addresses, as an "identity" type.
 */
Bt::AddrType bt_le_type(uint8_t type)
{
	return type == BD_ADDR_TYPE_LE_RANDOM || type == BD_ADDR_TYPE_LE_RANDOM_IDENTITY ?
	       Bt::ADDR_LE_RANDOM : Bt::ADDR_LE_PUBLIC;
}

void set_addr(Bt::Address *addr, const bd_addr_t bytes, Bt::AddrType type)
{
	memcpy(addr->bytes, bytes, sizeof(addr->bytes));
	addr->type = type;
}

/* For the trace: "Classic", "LE public" or "LE random", then the address */
const char *type_str(const Bt::Address *addr)
{
	switch (addr->type) {
	case Bt::ADDR_CLASSIC:
		return "Classic";
	case Bt::ADDR_LE_PUBLIC:
		return "LE public";
	case Bt::ADDR_LE_RANDOM:
		return "LE random";
	}
	return "?";
}

const char *addr_str(const Bt::Address *addr)
{
	return bd_addr_to_str(addr->bytes);
}

/* What to show for a failed connection or pairing */
const char *error_text(uint8_t status)
{
	switch (status) {
	case ERROR_CODE_PAGE_TIMEOUT:
	case ERROR_CODE_CONNECTION_TIMEOUT:
		return "Not responding";
	case ERROR_CODE_AUTHENTICATION_FAILURE:
	case ERROR_CODE_PIN_OR_KEY_MISSING:
		return "Authentication failed";
	case ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION:
		return "Refused";
	case ERROR_CODE_CONNECTION_REJECTED_DUE_TO_LIMITED_RESOURCES:
		return "Too many connections";
	}
	return "Connection failed";
}

/* Call a remembered Classic device, showing it Connecting... until it answers or the
 * call times out (hid.cpp). Return false if the call couldn't start. Called with the
 * lock held.
 */
static bool call_classic(Known *k)
{
	g_known.set_connecting(k, true);
	if (hid_host_connect(k->dev.addr.bytes, HID_PROTOCOL_MODE_REPORT, &k->cid) ==
	    ERROR_CODE_SUCCESS)
		return true;
	k->cid = 0;
	g_known.set_connecting(k, false);
	return false;
}

/* Once Bluetooth is up, at boot or turned on, call each remembered Classic device that
 * isn't kept off, as Connect does: it doesn't have to call the box first, which it may
 * do late or not be heard doing. One asleep doesn't answer, and calls the box itself
 * when it wakes. Called with the lock held.
 */
static void call_classics()
{
	for (Known &k : g_known) {
		if (is_le(&k.dev.addr) || k.kept_off || k.dev.connected || k.dev.connecting ||
		    k.cid)
			continue;
		tlog_info(LogSub_Bt, "calling %s", addr_str(&k.dev.addr));
		if (!call_classic(&k))
			tlog_info(LogSub_Bt, "calling %s: can't call it", addr_str(&k.dev.addr));
	}
}

/* HCI and GAP events, and hid_host's (HCI_EVENT_HID_META) */
static void hci_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
	bd_addr_t bytes;

	if (packet_type != HCI_EVENT_PACKET)
		return;
	switch (hci_event_packet_get_type(packet)) {
	case BTSTACK_EVENT_STATE:
		/* HCI up: start what was waiting for it */
		if (btstack_event_state_get_state(packet) != HCI_STATE_WORKING)
			break;
		tlog_info(LogSub_Bt, "up");
		g_scanner.hci_up();
		g_connections.le_rearm();
		call_classics();
		break;

	case GAP_EVENT_INQUIRY_RESULT:
		if (g_scanner.scanning())
			g_scanner.inquiry_result(packet);
		break;

	case GAP_EVENT_INQUIRY_COMPLETE:
		g_scanner.inquiry_complete();
		break;

	case HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE:
		g_scanner.name_result(packet);
		break;

	case GAP_EVENT_ADVERTISING_REPORT:
		if (g_scanner.scanning())
			g_scanner.advertising_report(packet);
		break;

	case HCI_EVENT_CONNECTION_COMPLETE:
		/* Classic: the link to the device being paired is up, the
		 * pairing itself comes next
		 */
		hci_event_connection_complete_get_bd_addr(packet, bytes);
		trace("connection: %s, status %02x", bd_addr_to_str(bytes),
		      hci_event_connection_complete_get_status(packet));
		if (g_pairing.active_classic(bytes) &&
		    hci_event_connection_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
			g_pairing.handle = hci_event_connection_complete_get_connection_handle(packet);
			g_pairing.set(Bt::PAIR_AUTHENTICATING);
		}
		break;

	case HCI_EVENT_PIN_CODE_REQUEST:
		/* Legacy pairing: a keyboard gets a random PIN to type, a
		 * mouse the usual 0000. Nobody else gets one.
		 */
		hci_event_pin_code_request_get_bd_addr(packet, bytes);
		trace("PIN request from %s", bd_addr_to_str(bytes));
		if (!g_pairing.active_classic(bytes)) {
			gap_pin_code_negative(bytes);
		} else if (g_pairing.dev.kind == Bt::KIND_KEYBOARD ||
			   g_pairing.dev.kind == Bt::KIND_COMBO) {
			char pin[8];

			g_pairing.passkey = Tdl::rand32() % 1000000;
			snprintf(pin, sizeof(pin), "%06lu", (unsigned long)g_pairing.passkey);
			gap_pin_code_response(bytes, pin);
			g_pairing.set(Bt::PAIR_PASSKEY);
		} else {
			gap_pin_code_response(bytes, "0000");
		}
		break;

	case HCI_EVENT_USER_PASSKEY_NOTIFICATION:
		/* Secure Simple Pairing: the passkey to type on the keyboard */
		hci_event_user_passkey_notification_get_bd_addr(packet, bytes);
		trace("passkey %06lu for %s",
		      (unsigned long)hci_event_user_passkey_notification_get_numeric_value(packet),
		      bd_addr_to_str(bytes));
		if (g_pairing.active_classic(bytes)) {
			g_pairing.passkey = hci_event_user_passkey_notification_get_numeric_value(packet);
			g_pairing.set(Bt::PAIR_PASSKEY);
		}
		break;

	case HCI_EVENT_USER_CONFIRMATION_REQUEST:
		/* Secure Simple Pairing, "just works": only for the device
		 * being paired
		 */
		hci_event_user_confirmation_request_get_bd_addr(packet, bytes);
		trace("confirmation request from %s, %s", bd_addr_to_str(bytes),
		      g_pairing.active_classic(bytes) ? "confirmed" : "refused");
		if (g_pairing.active_classic(bytes))
			gap_ssp_confirmation_response(bytes);
		else
			gap_ssp_confirmation_negative(bytes);
		break;

	case HCI_EVENT_DISCONNECTION_COMPLETE:
		g_connections.disconnection_complete(packet);
		break;

	case HCI_EVENT_MODE_CHANGE:
		mode_change(packet);
		break;

	/* Classic pairing steps, only for the trace: BTstack answers them */
	case HCI_EVENT_IO_CAPABILITY_RESPONSE:
		hci_event_io_capability_response_get_bd_addr(packet, bytes);
		trace("IO capability of %s: %u, authentication %02x", bd_addr_to_str(bytes),
		      hci_event_io_capability_response_get_io_capability(packet),
		      hci_event_io_capability_response_get_authentication_requirements(packet));
		break;

	case HCI_EVENT_LINK_KEY_REQUEST:
		hci_event_link_key_request_get_bd_addr(packet, bytes);
		trace("link key request from %s", bd_addr_to_str(bytes));
		break;

	case HCI_EVENT_LINK_KEY_NOTIFICATION:
		trace("new link key");
		break;

	case HCI_EVENT_SIMPLE_PAIRING_COMPLETE:
		hci_event_simple_pairing_complete_get_bd_addr(packet, bytes);
		trace("simple pairing with %s: status %02x", bd_addr_to_str(bytes),
		      hci_event_simple_pairing_complete_get_status(packet));
		break;

	case HCI_EVENT_AUTHENTICATION_COMPLETE:
		trace("authentication: handle %04x, status %02x",
		      hci_event_authentication_complete_get_connection_handle(packet),
		      hci_event_authentication_complete_get_status(packet));
		break;

	case HCI_EVENT_ENCRYPTION_CHANGE:
		trace("encryption: handle %04x, status %02x, %s",
		      hci_event_encryption_change_get_connection_handle(packet),
		      hci_event_encryption_change_get_status(packet),
		      hci_event_encryption_change_get_encryption_enabled(packet) ? "on" : "off");
		break;

	case HCI_EVENT_META_GAP:
		if (hci_event_gap_meta_get_subevent_code(packet) == GAP_SUBEVENT_LE_CONNECTION_COMPLETE)
			g_connections.le_connection_complete(packet);
		break;

	case HCI_EVENT_HID_META:
		g_hid.hid_event(packet);
		break;
	}
}

/*
 * The poll loop's side
 */

/* Events for one poll: at most a new and an update per scan result,
 * plus one of each of the others
 */
#define MAX_EVENTS	(2 * Bt::FOUND_MAX + 5)

class BtPoller : public Tdl::Poller {
protected:
	void poll();
};

static BtPoller *s_poller;
static Tdl::EventEmitter *s_emitter;

/* Copy what changed from BTstack's side, then tell about it */
void BtPoller::poll()
{
	uint32_t ev_type[MAX_EVENTS];
	unsigned int ev_data[MAX_EVENTS];
	unsigned int n = 0;

	lock();

	/* Remembered devices: added, forgotten, connected, disconnected */
	if (g_known.changed() || g_known.conn_changed()) {
		s_view.known_count = 0;
		for (Known &k : g_known)
			s_view.known[s_view.known_count++] = k.dev;
	}
	if (g_known.changed()) {
		ev_type[n] = BT_EV_KNOWN;
		ev_data[n++] = 0;
	}

	/* Scan results: updated ones, then new ones (the list only grows
	 * during a scan, so the new ones are at the end)
	 */
	for (unsigned int i = 0; i < s_view.found_count; i++) {
		if (!(g_scanner.updated() & (1u << i)))
			continue;
		s_view.found[i] = g_scanner.device(i);
		ev_type[n] = BT_EV_FOUND_UPDATE;
		ev_data[n++] = i;
	}
	for (unsigned int i = s_view.found_count; i < g_scanner.count(); i++) {
		s_view.found[i] = g_scanner.device(i);
		ev_type[n] = BT_EV_FOUND_NEW;
		ev_data[n++] = i;
	}
	s_view.found_count = g_scanner.count();
	s_view.scanning = g_scanner.scanning();
	if (g_scanner.done()) {
		ev_type[n] = BT_EV_SCAN_DONE;
		ev_data[n++] = 0;
	}

	if (g_pairing.changed()) {
		s_view.pair_state = g_pairing.state();
		s_view.pair_passkey = g_pairing.passkey;
		s_view.pair_error = g_pairing.error();
		ev_type[n] = BT_EV_PAIR;
		ev_data[n++] = 0;
	}
	if (g_known.conn_changed()) {
		ev_type[n] = BT_EV_CONNECTION;
		ev_data[n++] = 0;
	}

	/* The keyboards' LEDs */
	for (Known &k : g_known) {
		BtHidDevice *h = k.hid;

		if (!h)
			continue;
		if (h->le)
			h->update_leds(hids_host_descriptor_storage_get_descriptor_data(h->cid, 0),
				       hids_host_descriptor_storage_get_descriptor_len(h->cid, 0));
		else
			h->update_leds(hid_descriptor_storage_get_descriptor_data(h->cid),
				       hid_descriptor_storage_get_descriptor_len(h->cid));
	}

	g_known.clear_changes();
	g_pairing.clear_changes();
	g_scanner.clear_changes();
	unlock();

	/* Last, without the lock: a receiver may call bt.h's functions */
	for (unsigned int i = 0; i < n; i++)
		s_emitter->emit(ev_type[i], (uint32_t)ev_data[i]);
}

} /* namespace BtPico */

using namespace BtPico;

/*
 * bt.h's functions
 */

bool Bt::init(Tdl::PollLoop *loop, Tdl::KVStore *settings)
{
	uint8_t b;

	if (s_poller)
		return true;
	s_settings = settings;
	if (settings->valid() && settings->get(Bt::SETTING_ON, &b, 1) == 1)
		g_on = b;

	/* The CYW43, and BTstack on it */
	if (!cyw43_up())
		return false;

	for (unsigned int i = 0; i < BT_HID_DEVICES; i++)
		HidManager::add_free(new BtHidDevice());

	lock();
	g_pairing.init();
	s_view.pair_error = "";

	/* The protocols: L2CAP (Classic HID's channels), the Security
	 * Manager (LE pairing), the GATT client (LE HID). TalkBox only
	 * displays: passkeys are typed on the device, numeric comparisons
	 * are confirmed. Secure Connections when the device can, always
	 * bonding, to remember the keys, and MITM protection: keyboards
	 * want it (a passkey), and some refuse to pair at once without it
	 * (SMP reason 0x03). Devices that can't do it, like mice, still
	 * pair with "just works".
	 *
	 * With ENABLE_LE_SECURE_CONNECTIONS, sm_init() turns on Secure
	 * Connections only mode, which refuses devices that only do legacy
	 * pairing (a Rapoo keyboard does): off, Secure Connections is used
	 * with the devices that can.
	 */
	l2cap_init();
	sm_init();
	sm_set_secure_connections_only_mode(false);
	sm_set_io_capabilities(IO_CAPABILITY_DISPLAY_ONLY);
	sm_set_authentication_requirements(SM_AUTHREQ_SECURE_CONNECTION | SM_AUTHREQ_MITM_PROTECTION |
					   SM_AUTHREQ_BONDING);
	gatt_client_init();

	/* A GATT server with only our name: some devices ask for things
	 * on their own (MTU, our name), and drop the connection when
	 * nobody answers
	 */
	static const char name[] = "TalkBox";

	att_db_util_init();
	att_db_util_add_service_uuid16(ORG_BLUETOOTH_SERVICE_GENERIC_ACCESS);
	att_db_util_add_characteristic_uuid16(ORG_BLUETOOTH_CHARACTERISTIC_GAP_DEVICE_NAME,
					      ATT_PROPERTY_READ, ATT_SECURITY_NONE,
					      ATT_SECURITY_NONE, (uint8_t *)name, strlen(name));
	att_server_init(att_db_util_get_address(), nullptr, nullptr);

	/* HID hosts, Classic and LE, each with room for the descriptors */
	hid_host_init(s_hid_desc, sizeof(s_hid_desc));
	hid_host_register_packet_handler(hci_event);
	hids_host_init(s_hids_desc, sizeof(s_hids_desc));

	/* LE: the slow reconnect scan, and the pace's intervals */
	apply_pace();

	/* Classic: what we are, how we pair (Secure Simple Pairing,
	 * displaying only, bonding), and the master of our links. Not
	 * discoverable, nobody needs to find us; connectable when on, so
	 * that remembered devices can connect back.
	 */
	gap_set_local_name(name);
	gap_set_class_of_device(COD_HOST);
	gap_ssp_set_io_capability(SSP_IO_CAPABILITY_DISPLAY_ONLY);
	gap_ssp_set_authentication_requirement(SSP_IO_AUTHREQ_MITM_PROTECTION_NOT_REQUIRED_GENERAL_BONDING);
	gap_set_default_link_policy_settings(LM_LINK_POLICY_ENABLE_SNIFF_MODE |
					     LM_LINK_POLICY_ENABLE_ROLE_SWITCH);
	hci_set_master_slave_policy(HCI_ROLE_MASTER);
	gap_discoverable_control(0);
	gap_connectable_control(g_on);
	gap_register_classic_connection_filter(classic_accept);

	s_hci_cb.callback = hci_event;
	hci_add_event_handler(&s_hci_cb);
	s_sm_cb.callback = Pairing::sm_event;
	sm_add_event_handler(&s_sm_cb);

	g_known.load();
	s_view.known_count = 0;
	for (Known &k : g_known) {
		s_view.known[s_view.known_count++] = k.dev;
		tlog_info(LogSub_Bt, "remembered %s %s, kind %d, \"%s\"", type_str(&k.dev.addr),
			  addr_str(&k.dev.addr), k.dev.kind, k.dev.name);
	}
	if (!g_on)
		tlog_info(LogSub_Bt, "off");

	/* BTSTACK_EVENT_STATE says when it is up */
	hci_power_control(HCI_POWER_ON);
	unlock();

	s_emitter = new Tdl::EventEmitter();
	s_poller = new BtPoller();
	s_poller->attach(loop);
	return true;
}

void Bt::set_event_target(Tdl::EventReceiver *target)
{
	if (s_emitter)
		s_emitter->set_target(target);
}

/* See bt_pico.h for what off does. The disconnections that follow clean up after each
 * device, as when it goes away by itself.
 */
void Bt::set_enabled(bool on)
{
	if (!s_poller || on == g_on)
		return;

	uint8_t b = on;

	if (s_settings->valid())
		s_settings->set(Bt::SETTING_ON, &b, 1);

	lock();
	tlog_info(LogSub_Bt, "%s", on ? "on" : "off");
	g_on = on;
	if (on) {
		gap_connectable_control(1);
		g_connections.le_rearm();
		unlock();
		return;
	}

	if (g_scanner.scanning()) {
		g_scanner.stop(false);
		s_view.scanning = false;
	}
	g_pairing.stop();
	gap_auto_connection_stop_all();
	gap_connectable_control(0);
	for (Known &k : g_known) {
		g_known.set_connecting(&k, false);
		drop_link(&k);
	}
	unlock();
}

void Bt::set_pace(Pace pace)
{
	if (!s_poller || pace == s_pace)
		return;
	lock();
	s_pace = pace;
	apply_pace();
	tlog_info(LogSub_Bt, "pace: %s", PACES[pace].name);
	unlock();
}

bool Bt::enabled()
{
	return g_on;
}

bool Bt::address(uint8_t addr[6])
{
	static const uint8_t NONE[6] = {};
	bd_addr_t a;

	if (!s_poller)
		return false;
	lock();
	gap_local_bd_addr(a);
	unlock();
	memcpy(addr, a, 6);
	return memcmp(addr, NONE, 6) != 0;
}

bool Bt::busy()
{
	return s_view.scanning || s_view.pair_state == PAIR_CONNECTING ||
	       s_view.pair_state == PAIR_AUTHENTICATING || s_view.pair_state == PAIR_PASSKEY;
}

unsigned int Bt::known_count()
{
	return s_view.known_count;
}

const Bt::Device *Bt::known_info(unsigned int i)
{
	return i < s_view.known_count ? &s_view.known[i] : nullptr;
}

/* Disconnect, drop the keys, and drop it from both lists. bt.h says the
 * pointers to the remembered devices only last until forget(), so the
 * poll loop's list changes now too.
 */
void Bt::forget(const Address *addr)
{
	if (!s_poller)
		return;

	/* addr may point into the lists, which are about to move */
	Address gone = *addr;

	lock();
	tlog_info(LogSub_Bt, "forget %s %s", type_str(&gone), addr_str(&gone));
	Known *k = g_known.find(&gone);

	if (k) {
		if (is_le(&gone)) {
			g_connections.le_unwatch(&gone);
			if (k->cid)
				hids_host_disconnect(k->cid);
			if (k->handle != HCI_CON_HANDLE_INVALID)
				gap_disconnect(k->handle);
			gap_delete_bonding(le_addr_type(&gone), gone.bytes);
		} else {
			if (k->cid)
				hid_host_disconnect(k->cid);
			gap_drop_link_key_for_bd_addr(gone.bytes);
		}
		g_known.set_connected(k, false);
		/* Its disconnection will find it gone */
		g_hid.dead(k);
		g_known.remove(k);
		g_known.save();
		g_scanner.set_paired(&gone, false);
	}

	for (unsigned int j = 0; j < s_view.known_count; j++) {
		if (!same_addr(&s_view.known[j].addr, &gone))
			continue;
		memmove(&s_view.known[j], &s_view.known[j + 1],
			(s_view.known_count - j - 1) * sizeof(s_view.known[0]));
		s_view.known_count--;
		break;
	}
	unlock();
}

/* Keep it off no more, in flash too, and call it if it is Classic: an LE device comes
 * back through the whitelist when it next advertises
 */
void Bt::connect(const Address *addr)
{
	if (!s_poller)
		return;
	lock();

	Known *k = g_known.find(addr);

	if (!k || k->dev.connected || k->dev.connecting) {
		unlock();
		return;
	}
	tlog_info(LogSub_Bt, "connect %s %s", type_str(addr), addr_str(addr));
	if (k->kept_off) {
		k->kept_off = false;
		g_known.save();
	}
	if (!g_on) {
		unlock();
		return;
	}
	if (is_le(addr)) {
		g_known.set_connecting(k, true);
		g_connections.le_watch(addr);
	} else if (!k->cid && !call_classic(k)) {
		tlog_info(LogSub_Bt, "connect %s: can't call it", addr_str(addr));
	}
	unlock();
}

/* Keep it off, in flash too, stop looking for it, and drop its link */
void Bt::disconnect(const Address *addr)
{
	if (!s_poller)
		return;
	lock();

	Known *k = g_known.find(addr);

	if (!k || (k->kept_off && !k->dev.connected)) {
		unlock();
		return;
	}
	tlog_info(LogSub_Bt, "disconnect %s %s", type_str(addr), addr_str(addr));
	k->kept_off = true;
	g_known.save();
	g_known.set_connecting(k, false);
	if (is_le(addr))
		g_connections.le_unwatch(addr);
	drop_link(k);
	unlock();
}

/* Both lists cleared now, as bt.h says */
void Bt::scan_start()
{
	if (!s_poller || !g_on)
		return;
	lock();
	trace("scan: start");
	g_scanner.start();
	s_view.found_count = 0;
	s_view.scanning = true;
	unlock();
}

void Bt::scan_stop()
{
	if (!s_poller)
		return;
	lock();
	trace("scan: stop");
	g_scanner.stop(false);
	s_view.scanning = false;
	unlock();
}

bool Bt::scanning()
{
	return s_view.scanning;
}

unsigned int Bt::found_count()
{
	return s_view.found_count;
}

const Bt::Device *Bt::found_info(unsigned int i)
{
	return i < s_view.found_count ? &s_view.found[i] : nullptr;
}

void Bt::pair_start(const Address *addr)
{
	if (!s_poller || !g_on)
		return;
	lock();
	g_pairing.start(addr);
	unlock();
}

void Bt::pair_stop()
{
	if (!s_poller)
		return;
	lock();
	g_pairing.stop();
	unlock();
}

Bt::PairState Bt::pair_state()
{
	return s_view.pair_state;
}

uint32_t Bt::pair_passkey()
{
	return s_view.pair_state == PAIR_PASSKEY ? s_view.pair_passkey : 0;
}

const char *Bt::pair_error()
{
	return s_view.pair_error ? s_view.pair_error : "";
}
