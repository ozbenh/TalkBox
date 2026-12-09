/*
 * Bluetooth on the Pico: the LE connections through the whitelist, and
 * the connections' ups and downs (bt_pico.h)
 */
#include "bt_pico.h"

namespace BtPico {

Connections g_connections;

void Connections::le_watch(const Bt::Address *addr)
{
	if (!g_on)
		return;
	gap_auto_connection_start(le_addr_type(addr), addr->bytes);
}

void Connections::le_unwatch(const Bt::Address *addr)
{
	gap_auto_connection_stop(le_addr_type(addr), addr->bytes);
}

/* BTstack stops connecting when a connection completes, connected or
 * not: start again for the devices still wanted, the remembered LE
 * devices that aren't connected or kept off, and the LE device being
 * paired
 */
void Connections::le_rearm()
{
	for (Known &k : g_known)
		if (is_le(&k.dev.addr) && k.handle == HCI_CON_HANDLE_INVALID && !k.kept_off)
			le_watch(&k.dev.addr);
	if (g_pairing.state() == Bt::PAIR_CONNECTING && is_le(&g_pairing.dev.addr))
		le_watch(&g_pairing.dev.addr);
}

/*
 * Connections
 */

/* GAP_SUBEVENT_LE_CONNECTION_COMPLETE: a device from the whitelist
 * connected, or connecting failed
 */
void Connections::le_connection_complete(const uint8_t *packet)
{
	uint8_t status = gap_subevent_le_connection_complete_get_status(packet);
	hci_con_handle_t handle = gap_subevent_le_connection_complete_get_connection_handle(packet);
	bd_addr_t bytes;
	Bt::Address addr;

	trace("LE connection: status %02x, handle %04x", status, handle);
	if (status != ERROR_CODE_SUCCESS) {
		/* Nobody connected: try again, the pairing's own time
		 * (PAIR_CONNECT_MS) still running
		 */
		le_rearm();
		return;
	}

	gap_subevent_le_connection_complete_get_peer_address(packet, bytes);
	set_addr(&addr, bytes,
		 bt_le_type(gap_subevent_le_connection_complete_get_peer_address_type(packet)));
	tlog_info(LogSub_Bt, "LE connection: to %s %s (BTstack type %u)", type_str(&addr),
		  addr_str(&addr),
		  gap_subevent_le_connection_complete_get_peer_address_type(packet));
	le_unwatch(&addr);

	/* Turned off while it connected: drop it */
	if (!g_on) {
		gap_disconnect(handle);
		return;
	}

	if (g_pairing.state() == Bt::PAIR_CONNECTING && same_addr(&addr, &g_pairing.dev.addr)) {
		/* The device being paired: pair (SM_EVENT_*) */
		g_pairing.handle = handle;
		g_pairing.set(Bt::PAIR_AUTHENTICATING);
		sm_request_pairing(handle);
	} else {
		Known *k = g_known.find(&addr);

		if (!k || k->kept_off) {
			/* Unknown, or connected just as it was kept off */
			gap_disconnect(handle);
		} else {
			/* Encrypt with the keys from the pairing, then the
			 * HID service (SM_EVENT_REENCRYPTION_COMPLETE)
			 */
			k->handle = handle;
			sm_request_pairing(handle);
		}
	}
	le_rearm();
}

/* HCI_EVENT_DISCONNECTION_COMPLETE: Classic or LE. Classic HID devices
 * are also told about by hid_host (HID_SUBEVENT_CONNECTION_CLOSED); LE
 * ones only here.
 */
void Connections::disconnection_complete(const uint8_t *packet)
{
	hci_con_handle_t handle = hci_event_disconnection_complete_get_connection_handle(packet);

	tlog_info(LogSub_Bt, "disconnected: handle %04x, reason %02x", handle,
		  hci_event_disconnection_complete_get_reason(packet));
	if (g_pairing.active() && g_pairing.handle == handle) {
		g_pairing.handle = HCI_CON_HANDLE_INVALID;
		g_pairing.cid = 0;
		g_pairing.fail(error_text(hci_event_disconnection_complete_get_reason(packet)));
	}

	/* A remembered LE device gone: watch for it again, unless it is kept off */
	Known *k = g_known.find_handle(handle);

	if (k && is_le(&k->dev.addr)) {
		k->handle = HCI_CON_HANDLE_INVALID;
		k->cid = 0;
		g_known.set_connected(k, false);
		g_hid.dead(k);
		if (!k->kept_off)
			le_watch(&k->dev.addr);
	}
}

/* An LE connection is encrypted with keys (new or from a pairing): on
 * to the HID service. A remembered device whose keys don't work any
 * more is dropped; the whitelist connects it again later.
 */
void Connections::le_secured(hci_con_handle_t handle, bool ok)
{
	trace("LE secured: handle %04x, %s", handle, ok ? "ok" : "failed");
	if (g_pairing.active() && handle == g_pairing.handle) {
		if (!ok)
			g_pairing.fail("Authentication failed");
		else if (hids_host_connect(handle, Hid::gatt_event, HID_PROTOCOL_MODE_REPORT,
					   &g_pairing.cid) != ERROR_CODE_SUCCESS)
			g_pairing.fail("No HID service");
		return;
	}

	Known *k = g_known.find_handle(handle);

	if (!k)
		return;
	if (!ok || hids_host_connect(handle, Hid::gatt_event, HID_PROTOCOL_MODE_REPORT,
				     &k->cid) != ERROR_CODE_SUCCESS)
		gap_disconnect(handle);
}

} /* namespace BtPico */
