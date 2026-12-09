/*
 * Bluetooth on the Pico: the connected devices' HID devices and their reports (bt_pico.h)
 */
#include "bt_pico.h"

namespace BtPico {

Hid g_hid;

/* A kind's HidDevice roles */
static uint8_t kind_roles(Bt::Kind kind)
{
	switch (kind) {
	case Bt::KIND_KEYBOARD:
		return HidDevice::ROLE_KEYBOARD;
	case Bt::KIND_MOUSE:
		return HidDevice::ROLE_MOUSE;
	case Bt::KIND_COMBO:
		return HidDevice::ROLE_KEYBOARD | HidDevice::ROLE_MOUSE;
	default:
		return HidDevice::ROLE_NONE;
	}
}

/* Claim it of the roles its descriptor names, or else of its kind. The
 * manager has only BtHidDevices on BUS_BT.
 */
void Hid::live(Known *k, const uint8_t *desc, uint16_t len)
{
	uint8_t roles = desc ? HidDevice::parse_descriptors(desc, len) : 0;

	if (k->hid)
		return;
	if (!roles)
		roles = kind_roles(k->dev.kind);
	if (!roles)
		return;
	k->hid = static_cast<BtHidDevice *>(HidManager::find_free(HidDevice::BUS_BT));
	if (!k->hid) {
		trace("HID: no device left for %s", addr_str(&k->dev.addr));
		return;
	}
	k->hid->cid = k->cid;
	k->hid->le = is_le(&k->dev.addr);
	HidManager::claim(k->hid, roles);
}

void Hid::dead(Known *k)
{
	if (k->hid) {
		HidManager::release(k->hid);
		k->hid = nullptr;
	}
}

/*
 * Input reports, to the connected devices' HID devices
 */

/* HCI_EVENT_HID_META: Classic HID, hid_host's events */
void Hid::hid_event(const uint8_t *packet)
{
	uint16_t cid;
	uint8_t status;
	bd_addr_t bytes;
	Known *k;

	switch (hci_event_hid_meta_get_subevent_code(packet)) {
	case HID_SUBEVENT_INCOMING_CONNECTION:
		/* A device connecting to us: only remembered ones are
		 * accepted, and not those kept off, which the connection
		 * filter (core.cpp) mostly stops before this
		 */
		cid = hid_subevent_incoming_connection_get_hid_cid(packet);
		hid_subevent_incoming_connection_get_address(packet, bytes);
		k = g_known.find_classic(bytes);
		if (k && k->kept_off)
			k = nullptr;
		trace("HID: incoming from %s, %s", bd_addr_to_str(bytes),
		      k ? "accepted" : "declined");
		if (k) {
			k->cid = cid;
			hid_host_accept_connection(cid, HID_PROTOCOL_MODE_REPORT);
		} else {
			hid_host_decline_connection(cid);
		}
		break;

	case HID_SUBEVENT_CONNECTION_OPENED:
		/* Ours (pairing) or theirs (a remembered device back),
		 * opened or failed
		 */
		cid = hid_subevent_connection_opened_get_hid_cid(packet);
		status = hid_subevent_connection_opened_get_status(packet);
		hid_subevent_connection_opened_get_bd_addr(packet, bytes);
		tlog_info(LogSub_Bt, "HID: opened %s, cid %04x, status %02x", bd_addr_to_str(bytes),
			  cid, status);
		if (g_pairing.active_classic(bytes)) {
			if (status == ERROR_CODE_SUCCESS) {
				g_pairing.cid = cid;
				g_pairing.done(nullptr, 0);	/* kind from the scan */
			} else {
				g_pairing.cid = 0;
				g_pairing.fail(error_text(status));
			}
			break;
		}
		k = g_known.find_classic(bytes);
		if (!k) {
			/* Neither remembered nor being paired: a pairing
			 * that was cancelled while connecting
			 */
			if (status == ERROR_CODE_SUCCESS)
				hid_host_disconnect(cid);
			break;
		}
		if (status == ERROR_CODE_SUCCESS && k->kept_off) {
			/* Connect's call, which disconnect() came after */
			k->cid = 0;
			hid_host_disconnect(cid);
		} else if (status == ERROR_CODE_SUCCESS) {
			/* Connected once its descriptor is in: until then it can't be used */
			k->cid = cid;
			g_known.set_connecting(k, true);
		} else {
			/* Connect's call failed, or a device's own call */
			k->cid = 0;
			g_known.set_connecting(k, false);
		}
		break;

	case HID_SUBEVENT_DESCRIPTOR_AVAILABLE:
		/* Comes after CONNECTION_OPENED, at once when the box called the
		 * device, after a query to it when the device called: the kind,
		 * if the scan didn't tell it, and the HID device. The device is
		 * connected now, and only now goes to sniff mode, so that the
		 * query runs at the link's full speed.
		 */
		cid = hid_subevent_descriptor_available_get_hid_cid(packet);
		status = hid_subevent_descriptor_available_get_status(packet);
		trace("HID: descriptor, cid %04x, status %02x", cid, status);
		k = g_known.find_cid(cid, false);
		if (!k)
			break;
		if (status == ERROR_CODE_SUCCESS) {
			const uint8_t *desc = hid_descriptor_storage_get_descriptor_data(cid);
			uint16_t desc_len = hid_descriptor_storage_get_descriptor_len(cid);

			g_known.set_kind(k, desc, desc_len);
			live(k, desc, desc_len);
		} else {
			tlog_info(LogSub_Bt, "HID: no descriptor from %s, status %02x",
				  addr_str(&k->dev.addr), status);
		}
		g_known.set_connected(k, true);
		pace_sniff(k);
		break;

	case HID_SUBEVENT_CONNECTION_CLOSED:
		cid = hid_subevent_connection_closed_get_hid_cid(packet);
		trace("HID: closed, cid %04x", cid);
		if (g_pairing.active() && g_pairing.cid == cid) {
			g_pairing.cid = 0;
			g_pairing.fail("Disconnected");
			break;
		}
		k = g_known.find_cid(cid, false);
		if (k) {
			k->cid = 0;
			k->mode = 0;		/* the next link starts active */
			g_known.set_connected(k, false);
			g_known.set_connecting(k, false);
			dead(k);
		}
		break;

	case HID_SUBEVENT_REPORT: {
		/* A DATA | Input header (0xa1), then the report */
		cid = hid_subevent_report_get_hid_cid(packet);
		const uint8_t *r = hid_subevent_report_get_report(packet);
		uint16_t len = hid_subevent_report_get_report_len(packet);

		k = g_known.find_cid(cid, false);
		if (k && k->hid && len > 1 && r[0] == 0xa1)
			k->hid->queue_report(hid_descriptor_storage_get_descriptor_data(cid),
					     hid_descriptor_storage_get_descriptor_len(cid),
					     r + 1, len - 1);
		break;
	}
	}
}

/* LE HID, hids_host's events: the callback given to hids_host_connect() */
void Hid::gatt_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
	uint16_t cid;
	uint8_t status;
	Known *k;

	if (hci_event_packet_get_type(packet) != HCI_EVENT_GATTSERVICE_META)
		return;
	switch (hci_event_gattservice_meta_get_subevent_code(packet)) {
	case GATTSERVICE_SUBEVENT_HID_SERVICE_CONNECTED:
		/* The HID service found and its reports subscribed to: the
		 * end of a pairing, or a remembered device back
		 */
		cid = gattservice_subevent_hid_service_connected_get_hids_cid(packet);
		status = gattservice_subevent_hid_service_connected_get_status(packet);
		tlog_info(LogSub_Bt, "HIDS: connected, cid %04x, status %02x", cid, status);
		if (g_pairing.active() && g_pairing.cid == cid) {
			if (status == ERROR_CODE_SUCCESS)
				g_pairing.done(hids_host_descriptor_storage_get_descriptor_data(cid, 0),
					       hids_host_descriptor_storage_get_descriptor_len(cid, 0));
			else
				g_pairing.fail("No HID service");
			break;
		}
		k = g_known.find_cid(cid, true);
		if (!k) {
			/* A pairing that was cancelled meanwhile */
			if (status == ERROR_CODE_SUCCESS)
				hids_host_disconnect(cid);
			break;
		}
		if (status == ERROR_CODE_SUCCESS) {
			const uint8_t *desc = hids_host_descriptor_storage_get_descriptor_data(cid, 0);
			uint16_t desc_len = hids_host_descriptor_storage_get_descriptor_len(cid, 0);

			g_known.set_connected(k, true);
			g_known.set_kind(k, desc, desc_len);
			g_hid.live(k, desc, desc_len);
		} else {
			gap_disconnect(k->handle);
		}
		break;

	case GATTSERVICE_SUBEVENT_HID_REPORT: {
		/* The report, after its report ID (put in by hids_host): of
		 * no use to the parser if the descriptor has none
		 */
		cid = gattservice_subevent_hid_report_get_hids_cid(packet);
		uint8_t index = gattservice_subevent_hid_report_get_service_index(packet);
		const uint8_t *r = gattservice_subevent_hid_report_get_report(packet);
		uint16_t len = gattservice_subevent_hid_report_get_report_len(packet);
		const uint8_t *desc = hids_host_descriptor_storage_get_descriptor_data(cid, index);
		uint16_t desc_len = hids_host_descriptor_storage_get_descriptor_len(cid, index);

		k = g_known.find_cid(cid, true);
		if (!k || !k->hid || !desc || !len)
			break;
		if (!btstack_hid_report_id_declared(desc, desc_len)) {
			r++;
			len--;
		}
		k->hid->queue_report(desc, desc_len, r, len);
		break;
	}
	}
}

} /* namespace BtPico */
