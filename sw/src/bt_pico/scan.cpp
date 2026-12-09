/*
 * Bluetooth on the Pico: scanning, Classic and LE (bt_pico.h)
 */
#include "bt_pico.h"

/* Inquiry rounds, in 1.28 s units. A scan repeats them, asking for the
 * names that the inquiry didn't give in between, until it stops.
 */
#define INQUIRY_LEN		4

/* LE scan: active, for the names in scan responses. Interval and window
 * in 0.625 ms units: listening half the time.
 */
#define LE_SCAN_INTERVAL	0x0060
#define LE_SCAN_WINDOW		0x0030

/* A Classic device's class of device: major class 5 is a peripheral,
 * and its minor class has a bit for a keyboard and one for a pointing
 * device (both for a combo)
 */
#define COD_MAJOR(cod)		(((cod) >> 8) & 0x1f)
#define COD_MAJOR_PERIPHERAL	5
#define COD_KEYBOARD		0x40
#define COD_POINTING		0x80

/* LE appearances: HID devices are 0x03c0 to 0x03ff, among which
 * keyboards and mice
 */
#define APPEARANCE_HID_MASK	0xffc0
#define APPEARANCE_HID		0x03c0
#define APPEARANCE_KEYBOARD	0x03c1
#define APPEARANCE_MOUSE	0x03c2

namespace BtPico {

Scanner g_scanner;

/* Stop scanning first, as a scan may already be on */
void Scanner::start()
{
	stop(false);
	m_count = 0;
	m_updated = 0;
	m_scanning = true;
	start_radio();
}

void Scanner::stop(bool done)
{
	if (!m_scanning)
		return;
	m_scanning = false;
	if (m_inquiry)
		gap_inquiry_stop();	/* GAP_EVENT_INQUIRY_COMPLETE follows */
	gap_stop_scan();
	if (done)
		m_done = true;
}

void Scanner::hci_up()
{
	m_hci_up = true;
	if (m_scanning)
		start_radio();
}

Found *Scanner::find(const Bt::Address *addr)
{
	for (unsigned int i = 0; i < m_count; i++)
		if (same_addr(&m_found[i].dev.addr, addr))
			return &m_found[i];
	return nullptr;
}

void Scanner::set_paired(const Bt::Address *addr, bool paired)
{
	Found *f = find(addr);

	if (f && f->dev.paired != paired) {
		f->dev.paired = paired;
		changed(f);
	}
}

void Scanner::clear_changes()
{
	m_done = false;
	m_updated = 0;
}

/* Start both sides of a scan, once HCI is up */
void Scanner::start_radio()
{
	if (!m_hci_up)
		return;
	gap_set_scan_params(1, LE_SCAN_INTERVAL, LE_SCAN_WINDOW, 0);	/* 1: active */
	gap_start_scan();
	round();
}

/* Start the next step of the Classic side of a scan: a name to ask for, or else another
 * inquiry round. One thing at a time: an inquiry and a name request don't run together.
 */
void Scanner::round()
{
	if (!m_scanning || !m_hci_up || m_inquiry || m_name_request)
		return;
	for (unsigned int i = 0; i < m_count; i++) {
		Found *f = &m_found[i];

		if (is_le(&f->dev.addr) || f->dev.name[0] || f->name_asked)
			continue;
		f->name_asked = true;
		/* The clock offset is only valid with bit 15 set */
		if (gap_remote_name_request(f->dev.addr.bytes, f->psrm,
					    f->clock_offset | 0x8000) == 0) {
			m_name_request = true;
			return;
		}
	}
	if (gap_inquiry_start(INQUIRY_LEN) == 0)
		m_inquiry = true;
}

/* Return the result for addr, a new one if there isn't one yet (*is_new). Return nullptr if
 * the device is remembered, or if there is no room left, which ends the scan.
 */
Found *Scanner::get(const Bt::Address *addr, bool *is_new)
{
	Found *f = find(addr);

	*is_new = false;
	if (f)
		return f;
	if (g_known.find(addr))
		return nullptr;
	if (m_count == Bt::FOUND_MAX) {
		stop(true);
		return nullptr;
	}
	f = &m_found[m_count++];
	memset(f, 0, sizeof(*f));
	f->dev.addr = *addr;
	*is_new = true;
	return f;
}

/* Mark a result already reported as changed, for BT_EV_FOUND_UPDATE */
void Scanner::changed(Found *f)
{
	m_updated |= 1u << (f - m_found);
}

/* GAP_EVENT_INQUIRY_RESULT: a Classic device answered the inquiry */
void Scanner::inquiry_result(const uint8_t *packet)
{
	uint32_t cod = gap_event_inquiry_result_get_class_of_device(packet);
	Bt::Kind kind;
	bd_addr_t bytes;
	Bt::Address addr;
	bool is_new;

	/* Only keyboards and pointing devices */
	if (COD_MAJOR(cod) != COD_MAJOR_PERIPHERAL || !(cod & (COD_KEYBOARD | COD_POINTING)))
		return;
	if (cod & COD_KEYBOARD)
		kind = (cod & COD_POINTING) ? Bt::KIND_COMBO : Bt::KIND_KEYBOARD;
	else
		kind = Bt::KIND_MOUSE;
	gap_event_inquiry_result_get_bd_addr(packet, bytes);
	set_addr(&addr, bytes, Bt::ADDR_CLASSIC);

	Found *f = get(&addr, &is_new);

	if (!f)
		return;
	f->dev.kind = kind;
	f->psrm = gap_event_inquiry_result_get_page_scan_repetition_mode(packet);
	f->clock_offset = gap_event_inquiry_result_get_clock_offset(packet);
	if (gap_event_inquiry_result_get_rssi_available(packet))
		f->dev.rssi = (int8_t)gap_event_inquiry_result_get_rssi(packet);

	/* Extended inquiry results can carry the name */
	if (gap_event_inquiry_result_get_name_available(packet) && !f->dev.name[0]) {
		size_t len = gap_event_inquiry_result_get_name_len(packet);

		if (len >= sizeof(f->dev.name))
			len = sizeof(f->dev.name) - 1;
		memcpy(f->dev.name, gap_event_inquiry_result_get_name(packet), len);
		f->dev.name[len] = 0;
		if (!is_new)
			changed(f);
	}
	if (is_new)
		trace("found %s %s, class %06lx, kind %d, \"%s\"", type_str(&addr), addr_str(&addr),
		      (unsigned long)cod, kind, f->dev.name);
}

/* An inquiry round is over: on to the next step */
void Scanner::inquiry_complete()
{
	m_inquiry = false;
	round();
}

/* HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE: a Classic device's name, asked
 * for by round(). Also comes, failed, when the request couldn't be
 * made.
 */
void Scanner::name_result(const uint8_t *packet)
{
	bd_addr_t bytes;
	Bt::Address addr;

	m_name_request = false;
	hci_event_remote_name_request_complete_get_bd_addr(packet, bytes);
	set_addr(&addr, bytes, Bt::ADDR_CLASSIC);
	trace("name of %s: status %02x, \"%s\"", addr_str(&addr),
	      hci_event_remote_name_request_complete_get_status(packet),
	      (const char *)hci_event_remote_name_request_complete_get_remote_name(packet));
	if (hci_event_remote_name_request_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
		const char *name =
			(const char *)hci_event_remote_name_request_complete_get_remote_name(packet);

		Found *f = find(&addr);

		if (f) {
			strncpy(f->dev.name, name, sizeof(f->dev.name) - 1);
			f->dev.name[sizeof(f->dev.name) - 1] = 0;
			changed(f);
		}
	}
	round();
}

/* GAP_EVENT_ADVERTISING_REPORT: an LE advertisement or scan response */
void Scanner::advertising_report(const uint8_t *packet)
{
	const uint8_t *data = gap_event_advertising_report_get_data(packet);
	uint8_t len = gap_event_advertising_report_get_data_length(packet);
	bool hid = false;
	uint16_t appearance = 0;
	const uint8_t *name = nullptr;
	uint8_t name_len = 0;
	ad_context_t ad;

	/* What it says: services, appearance, name (a complete one is
	 * better than a shortened one)
	 */
	for (ad_iterator_init(&ad, len, data); ad_iterator_has_more(&ad); ad_iterator_next(&ad)) {
		uint8_t type = ad_iterator_get_data_type(&ad);
		uint8_t dlen = ad_iterator_get_data_len(&ad);
		const uint8_t *d = ad_iterator_get_data(&ad);

		switch (type) {
		case BLUETOOTH_DATA_TYPE_INCOMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS:
		case BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS:
			for (uint8_t i = 0; i + 1 < dlen; i += 2)
				if (little_endian_read_16(d, i) ==
				    ORG_BLUETOOTH_SERVICE_HUMAN_INTERFACE_DEVICE)
					hid = true;
			break;
		case BLUETOOTH_DATA_TYPE_APPEARANCE:
			if (dlen >= 2)
				appearance = little_endian_read_16(d, 0);
			break;
		case BLUETOOTH_DATA_TYPE_SHORTENED_LOCAL_NAME:
			if (name)
				break;
			/* fall through */
		case BLUETOOTH_DATA_TYPE_COMPLETE_LOCAL_NAME:
			name = d;
			name_len = dlen;
			break;
		}
	}
	if ((appearance & APPEARANCE_HID_MASK) == APPEARANCE_HID)
		hid = true;

	bd_addr_t bytes;
	Bt::Address addr;
	bool is_new = false;
	Found *f = nullptr;

	gap_event_advertising_report_get_address(packet, bytes);
	set_addr(&addr, bytes, bt_le_type(gap_event_advertising_report_get_address_type(packet)));

	/* Only HID devices get in. A scan response, which has no service
	 * list, can still bring the name of one that is in.
	 */
	if (hid)
		f = get(&addr, &is_new);
	else
		f = find(&addr);
	if (!f)
		return;
	f->dev.rssi = gap_event_advertising_report_get_rssi(packet);
	if (is_new) {
		if (appearance == APPEARANCE_KEYBOARD)
			f->dev.kind = Bt::KIND_KEYBOARD;
		else if (appearance == APPEARANCE_MOUSE)
			f->dev.kind = Bt::KIND_MOUSE;
	}
	if (name && !f->dev.name[0]) {
		if (name_len >= sizeof(f->dev.name))
			name_len = sizeof(f->dev.name) - 1;
		memcpy(f->dev.name, name, name_len);
		f->dev.name[name_len] = 0;
		if (!is_new) {
			changed(f);
			trace("name of %s: \"%s\"", addr_str(&addr), f->dev.name);
		}
	}
	if (is_new)
		trace("found %s %s, appearance %04x, kind %d, \"%s\"", type_str(&addr),
		      addr_str(&addr), appearance, f->dev.kind, f->dev.name);
}

} /* namespace BtPico */
