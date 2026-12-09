/*
 * Bluetooth on the Pico: pairing, Classic and LE (bt_pico.h)
 */
#include "bt_pico.h"

namespace BtPico {

Pairing g_pairing;

void Pairing::init()
{
	handle = HCI_CON_HANDLE_INVALID;
	m_error = "";
	btstack_run_loop_set_timer_handler(&m_timer, timeout);
}

/* Classic: hid_host_connect() does it all (see the overview). LE: into
 * the whitelist, and on when it connects (le_connection_complete()).
 * Either way the device has PAIR_CONNECT_MS to connect.
 */
void Pairing::start(const Bt::Address *addr)
{
	if (active())
		return;

	tlog_info(LogSub_Bt, "pair: start %s %s", type_str(addr), addr_str(addr));

	/* No scanning while pairing */
	g_scanner.stop(true);

	/* The device's name and kind, from the scan */
	memset(&dev, 0, sizeof(dev));
	dev.addr = *addr;
	Found *f = g_scanner.find(addr);

	if (f)
		dev = f->dev;
	scan_addr = *addr;
	m_error = "";
	passkey = 0;
	handle = HCI_CON_HANDLE_INVALID;
	cid = 0;
	set(Bt::PAIR_CONNECTING);
	btstack_run_loop_set_timer(&m_timer, PAIR_CONNECT_MS);
	btstack_run_loop_add_timer(&m_timer);

	if (is_le(addr)) {
		g_connections.le_watch(addr);
	} else if (hid_host_connect(dev.addr.bytes, HID_PROTOCOL_MODE_REPORT,
				    &cid) != ERROR_CODE_SUCCESS) {
		cid = 0;
		fail("Can't connect");
	}
}

void Pairing::stop()
{
	if (active()) {
		drop();
		set(Bt::PAIR_CANCELLED);
	} else if (m_state != Bt::PAIR_IDLE) {
		m_error = "";
		set(Bt::PAIR_IDLE);
	}
}

bool Pairing::active() const
{
	return m_state == Bt::PAIR_CONNECTING ||
	       m_state == Bt::PAIR_AUTHENTICATING ||
	       m_state == Bt::PAIR_PASSKEY;
}

bool Pairing::active_classic(const bd_addr_t bytes) const
{
	return active() && !is_le(&dev.addr) && !memcmp(dev.addr.bytes, bytes, 6);
}

void Pairing::set(Bt::PairState state)
{
	static const char *const names[] = {
		"idle", "connecting", "authenticating", "passkey", "done", "failed", "cancelled",
	};

	trace("pair: %s", names[state]);
	m_state = state;
	m_changed = true;

	/* The time to connect only runs while connecting */
	if (state != Bt::PAIR_CONNECTING)
		btstack_run_loop_remove_timer(&m_timer);
}

/* Undo what a pairing that didn't finish left behind: its connection
 * (or the attempt to make it), and the keys of a device that isn't
 * remembered
 */
void Pairing::drop()
{
	Bt::Address *a = &dev.addr;

	if (is_le(a)) {
		if (!g_known.find(a))
			g_connections.le_unwatch(a);
		if (cid)
			hids_host_disconnect(cid);
		if (handle != HCI_CON_HANDLE_INVALID)
			gap_disconnect(handle);
		if (!g_known.find(a))
			gap_delete_bonding(le_addr_type(a), a->bytes);
	} else {
		/* hid_host_disconnect() does nothing until the HID channels
		 * are open, so drop the link itself too
		 */
		if (cid)
			hid_host_disconnect(cid);
		if (handle != HCI_CON_HANDLE_INVALID)
			gap_disconnect(handle);
		if (!g_known.find(a))
			gap_drop_link_key_for_bd_addr(a->bytes);
	}
	handle = HCI_CON_HANDLE_INVALID;
	cid = 0;
}

void Pairing::fail(const char *error)
{
	tlog_alert(LogSub_Bt, "pair: failing: %s", error);
	drop();
	m_error = error;
	set(Bt::PAIR_FAILED);
}

/* The device being paired took too long to connect */
void Pairing::timeout(btstack_timer_source_t *ts)
{
	if (g_pairing.m_state == Bt::PAIR_CONNECTING)
		g_pairing.fail("Not found");
}

/* Remember it with its connection. desc gives its kind if the scan didn't
 * tell it, and its HID device; Classic's comes later
 * (HID_SUBEVENT_DESCRIPTOR_AVAILABLE).
 */
void Pairing::done(const uint8_t *desc, uint16_t desc_len)
{
	Known *k = g_known.find(&dev.addr);

	if (!k) {
		k = g_known.add();
		if (!k) {
			fail("No room for more devices");
			return;
		}
	}

	tlog_info(LogSub_Bt, "pair: remembered %s %s, kind %d, \"%s\"", type_str(&dev.addr),
		  addr_str(&dev.addr), dev.kind, dev.name);
	k->dev = dev;
	k->dev.paired = true;
	k->dev.rssi = 0;
	k->dev.connecting = false;
	k->kept_off = false;
	g_known.set_connected(k, true);
	/* Classic connections are known by their HID cid only */
	k->handle = is_le(&k->dev.addr) ? handle : HCI_CON_HANDLE_INVALID;
	k->cid = cid;
	if (k->dev.kind == Bt::KIND_UNKNOWN && desc)
		k->dev.kind = kind_from_descriptor(desc, desc_len);
	if (desc)
		g_hid.live(k, desc, desc_len);
	g_known.save();
	g_scanner.set_paired(&scan_addr, true);

	handle = HCI_CON_HANDLE_INVALID;
	cid = 0;
	set(Bt::PAIR_DONE);
}

/* Uses g_pairing, as BTstack calls it as a plain function */
void Pairing::sm_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
	if (packet_type != HCI_EVENT_PACKET)
		return;
	switch (hci_event_packet_get_type(packet)) {
	case SM_EVENT_PAIRING_STARTED:
		trace("SM: pairing started, handle %04x",
		      sm_event_pairing_started_get_handle(packet));
		break;

	case SM_EVENT_JUST_WORKS_REQUEST:
		trace("SM: just works");
		sm_just_works_confirm(sm_event_just_works_request_get_handle(packet));
		break;

	case SM_EVENT_NUMERIC_COMPARISON_REQUEST:
		/* Nothing to compare with: TalkBox only displays */
		trace("SM: numeric comparison %06lu, confirmed",
		      (unsigned long)sm_event_numeric_comparison_request_get_passkey(packet));
		sm_numeric_comparison_confirm(sm_event_numeric_comparison_request_get_handle(packet));
		break;

	case SM_EVENT_PASSKEY_DISPLAY_NUMBER:
		/* The passkey to type on the keyboard being paired */
		trace("SM: passkey %06lu",
		      (unsigned long)sm_event_passkey_display_number_get_passkey(packet));
		if (g_pairing.active() &&
		    sm_event_passkey_display_number_get_handle(packet) == g_pairing.handle) {
			g_pairing.passkey = sm_event_passkey_display_number_get_passkey(packet);
			g_pairing.set(Bt::PAIR_PASSKEY);
		}
		break;

	case SM_EVENT_IDENTITY_CREATED:
		/* Paired with a device that uses private addresses: it is
		 * remembered by its identity address, which doesn't change
		 */
		if (g_pairing.active() &&
		    sm_event_identity_created_get_handle(packet) == g_pairing.handle) {
			bd_addr_t bytes;

			sm_event_identity_created_get_identity_address(packet, bytes);
			trace("SM: identity %s, type %u", bd_addr_to_str(bytes),
			      sm_event_identity_created_get_identity_addr_type(packet));
			set_addr(&g_pairing.dev.addr, bytes,
				 bt_le_type(sm_event_identity_created_get_identity_addr_type(packet)));
		}
		break;

	case SM_EVENT_PAIRING_COMPLETE:
		/* A new pairing: the device being paired, or a remembered
		 * device that lost its keys and paired again. The reason is
		 * the SMP reason code.
		 */
		trace("SM: pairing complete, status %02x, reason %02x",
		      sm_event_pairing_complete_get_status(packet),
		      sm_event_pairing_complete_get_reason(packet));
		g_connections.le_secured(sm_event_pairing_complete_get_handle(packet),
					 sm_event_pairing_complete_get_status(packet) == ERROR_CODE_SUCCESS);
		break;

	case SM_EVENT_REENCRYPTION_COMPLETE:
		/* A remembered device back, with the keys from its pairing */
		trace("SM: re-encryption, status %02x",
		      sm_event_reencryption_complete_get_status(packet));
		g_connections.le_secured(sm_event_reencryption_complete_get_handle(packet),
					 sm_event_reencryption_complete_get_status(packet) == ERROR_CODE_SUCCESS);
		break;
	}
}

} /* namespace BtPico */
