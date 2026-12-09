/*
 * Bluetooth on the Pico: BTstack on the CYW43, as the host of Classic
 * (BR/EDR HID) and LE (HID over GATT) keyboards and mice. This is bt.h's
 * implementation; sim/bt_sim.cpp is the simulator's. This header is shared
 * by its files, in src/bt_pico/:
 * - core.cpp: bt.h's functions, the lock, the poll loop's side, and
 *   BTstack's HCI events;
 * - known.cpp: the remembered devices;
 * - scan.cpp: scanning;
 * - pair.cpp: pairing;
 * - connect.cpp: the LE connections, and the connections' ups and downs;
 * - hid.cpp: the HID devices and their reports.
 *
 * Overview
 * --------
 *
 * Threads. BTstack runs in the background, from the CYW43's async context
 * (pico_cyw43_arch_none is the "threadsafe background" kind): its event
 * handlers below are called from a low priority interrupt, with the
 * async context's lock held. They work on the units' state: g_known,
 * g_scanner, g_connections, g_hid and g_pairing. bt.h's functions run in
 * the main loop and read their copy of it, BtView (core.cpp). The poll
 * loop (BtPoller::poll()) takes the lock, copies what changed from the
 * units to the view, lets go of the lock, then sends the BT_EV_* events.
 * bt.h's functions that act (scan_start(), pair_start(), forget()...)
 * take the lock too, as they call into BTstack and change the units. So
 * the pages only ever see the view change in the poll loop, as bt.h
 * promises.
 *
 * Scanning finds Classic and LE devices at the same time:
 * - Classic: inquiry rounds (gap_inquiry_start()), each result a
 *   GAP_EVENT_INQUIRY_RESULT. The class of device says whether it is a
 *   keyboard and/or a pointing device. When a round ends
 *   (GAP_EVENT_INQUIRY_COMPLETE), the names that the results didn't
 *   carry are asked for one at a time (gap_remote_name_request(), then
 *   HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE), then another round starts.
 * - LE: an active scan (gap_start_scan()), each advertisement or scan
 *   response a GAP_EVENT_ADVERTISING_REPORT. HID devices advertise the
 *   HID service (0x1812) or a HID appearance; the name may come in the
 *   scan response, after the advertisement.
 *
 * Pairing a Classic device:
 * 1. hid_host_connect(): BTstack connects (HCI_EVENT_CONNECTION_COMPLETE),
 *    then opens the HID channels, which needs authentication: pairing.
 * 2. TalkBox can only display, so: a keyboard gets a passkey to type
 *    (HCI_EVENT_USER_PASSKEY_NOTIFICATION), a mouse "just works"
 *    (HCI_EVENT_USER_CONFIRMATION_REQUEST, confirmed). Older devices use
 *    legacy pairing (HCI_EVENT_PIN_CODE_REQUEST): a keyboard gets a random
 *    PIN to type, a mouse the usual 0000. BTstack keeps the link key.
 * 3. HID_SUBEVENT_CONNECTION_OPENED: paired and connected, the device is
 *    remembered.
 *
 * Pairing an LE device:
 * 1. The device is added to the LE connection whitelist (see below):
 *    GAP_SUBEVENT_LE_CONNECTION_COMPLETE when it connects.
 * 2. sm_request_pairing(): the Security Manager pairs, with a passkey to
 *    type (SM_EVENT_PASSKEY_DISPLAY_NUMBER) or "just works"; it keeps the
 *    keys (SM_EVENT_PAIRING_COMPLETE).
 * 3. hids_host_connect(): the HID service is found and its reports
 *    subscribed to (GATTSERVICE_SUBEVENT_HID_SERVICE_CONNECTED): paired
 *    and connected, the device is remembered.
 *
 * Reconnecting remembered devices:
 * - Classic devices connect back by themselves when they wake up:
 *   HID_SUBEVENT_INCOMING_CONNECTION, accepted if the device is
 *   remembered, then HID_SUBEVENT_CONNECTION_OPENED.
 * - LE devices are connected to: every remembered LE device that isn't
 *   connected is in the whitelist, and BTstack keeps trying to connect to
 *   any of them (gap_auto_connection_start()). When one connects,
 *   sm_request_pairing() encrypts with the keys from its pairing
 *   (SM_EVENT_REENCRYPTION_COMPLETE), then hids_host_connect().
 *
 * The whitelist is also how the device being paired is connected to, so
 * there is never more than one LE connection being made, and nothing to
 * cancel: devices are only added to it and removed from it. BTstack stops
 * connecting when a connection completes, so connecting is restarted
 * then (le_rearm()).
 *
 * Remembered devices (name, kind, address) are kept in BTstack's TLV
 * store in flash, next to the link keys and LE bonds BTstack keeps there
 * itself. Forgetting a device drops its keys too.
 *
 * A connected keyboard or mouse gets a HID device in the HID manager
 * (hid_manager.h), which its reports go to (hid.cpp).
 *
 * Turning Bluetooth off keeps HCI up, as BTstack's power off would leave
 * the controller connecting to the whitelist with no HCI to stop it. Off
 * stops the scan and any pairing, empties the whitelist, disconnects
 * every device, and turns page scan off (not connectable), so that the
 * radio is left to Wi-Fi. On turns page scan back on and fills the
 * whitelist again.
 */

#ifndef __BT_PICO_H
#define __BT_PICO_H

#include <cstdio>
#include <cstring>

#include "pico/cyw43_arch.h"
#include "btstack.h"

#include "tdl_common.h"

#include "log_subsystems.h"

#include "bt.h"
#include "hid_manager.h"

/* How long the device being paired has to connect before the pairing
 * fails: an LE device that stopped advertising is waited for until then
 */
#define PAIR_CONNECT_MS		15000

/* The steps of what happens, in the log at the debug level */
#define trace(...)		tlog_debug(LogSub_Bt, __VA_ARGS__)

namespace BtPico {

/* A connected keyboard or mouse, for its reports (hid_manager.h), and its HID connection:
 * hid_host's cid (Classic) or hids_host's (LE)
 */
class BtHidDevice : public HidDevice {
public:
	BtHidDevice() : HidDevice(BUS_BT), cid(0), le(false) { }

	uint16_t		cid;
	bool			le;

protected:
	/* BTstack reads the report when it sends it, so keep it here. It adds the ID. */
	virtual bool send_leds(uint8_t report_id, uint8_t leds) override
	{
		led_report = leds;
		if (le)
			return hids_host_send_write_report(cid, report_id, HID_REPORT_TYPE_OUTPUT,
							   &led_report, 1) == ERROR_CODE_SUCCESS;
		return hid_host_send_set_report(cid, HID_REPORT_TYPE_OUTPUT,
						report_id ? report_id : HID_REPORT_ID_UNDEFINED,
						&led_report, 1) == ERROR_CODE_SUCCESS;
	}

private:
	uint8_t			led_report;
};

/* A remembered device, BTstack's side of it */
struct Known {
	Bt::Device		dev;
	hci_con_handle_t	handle;	/* LE: its connection, if connected */
	uint16_t		cid;	/* Classic: hid_host's; LE: hids_host's */
	BtHidDevice *		hid;	/* connected, with its descriptor: its device */
	bool			kept_off; /* Bt::disconnect(): not connected again */
	uint8_t			mode;	/* Classic: its link's, from HCI_EVENT_MODE_CHANGE */
};

/* The remembered devices, BTstack's side, and their copy in the TLV store. Only used with the
 * lock held, like the rest of BTstack's side.
 */
class KnownList {
public:
	/* Walk the devices: for (Known &k : g_known) */
	inline Known *	begin()			{ return m_devices; }
	inline Known *	end()			{ return m_devices + m_count; }
	inline unsigned int count() const	{ return m_count; }

	/* Return the device with this address, nullptr if there is none */
	Known *		find(const Bt::Address *addr);

	/* Return the Classic device with this address from a Classic event, nullptr if there
	 * is none
	 */
	Known *		find_classic(const bd_addr_t bytes);

	/* Return the device with this HID connection, nullptr if there is none. hid_host's
	 * (Classic) and hids_host's (LE) cids are counted apart.
	 */
	Known *		find_cid(uint16_t cid, bool le);

	/* Return the LE device with this connection, nullptr if there is none. Only LE devices
	 * have handles.
	 */
	Known *		find_handle(hci_con_handle_t handle);

	/* Add a device at the end, without a HID device, for the caller to fill in. Return
	 * nullptr if the list is full.
	 */
	Known *		add();

	/* Remove a device. The ones after it move down. */
	void		remove(Known *k);

	/* Write the list to the TLV store, after a change, and note the change for the
	 * poll loop
	 */
	void		save();

	/* Read the list from the TLV store, at start */
	void		load();

	/* Set a device's kind from its HID descriptor, if the scan didn't tell it */
	void		set_kind(Known *k, const uint8_t *desc, uint16_t len);

	/* Note a device connected or not, which ends connecting, or connecting */
	void		set_connected(Known *k, bool connected);
	void		set_connecting(Known *k, bool connecting);

	/* For the poll loop: whether the list changed since the last poll, and whether a
	 * device connected or disconnected, or its kind changed (the main screen's icons).
	 * clear_changes() starts the next poll's count.
	 */
	inline bool	changed() const			{ return m_changed; }
	inline bool	conn_changed() const		{ return m_conn_changed; }
	inline void	clear_changes()			{ m_changed = m_conn_changed = false; }

private:
	Known		m_devices[Bt::KNOWN_MAX];
	unsigned int	m_count;
	bool		m_changed;
	bool		m_conn_changed;
};

extern KnownList g_known;

/* A scan result, BTstack's side of it */
struct Found {
	Bt::Device	dev;
	uint8_t		psrm;		/* Classic: page scan repetition mode and */
	uint16_t	clock_offset;	/* clock offset, to ask for its name */
	bool		name_asked;
};

/* The scan for keyboards and mice, Classic (inquiry, then the names it didn't give) and LE
 * (advertisements), and its results. Only used with the lock held.
 */
class Scanner {
public:
	/* Clear the results and scan, from Bt::scan_start(). The radio starts at once if HCI is
	 * up, or else at hci_up().
	 */
	void		start();

	/* Stop scanning, from bt.h or when pairing starts. done says it stopped on its own,
	 * for BT_EV_SCAN_DONE.
	 */
	void		stop(bool done);

	/* Note that HCI is up, when it comes up, and start the radio if start() came
	 * before it
	 */
	void		hci_up();

	inline bool	scanning() const		{ return m_scanning; }

	/* Return the result with this address, nullptr if there is none */
	Found *		find(const Bt::Address *addr);

	/* Set the paired mark of the result with this address, when a device is remembered
	 * or forgotten
	 */
	void		set_paired(const Bt::Address *addr, bool paired);

	/* For the poll loop: the results, which only grow during a scan, the ones changed
	 * since the last poll (a bit per index), and whether the scan stopped on its own.
	 * clear_changes() starts the next poll's count.
	 */
	inline unsigned int count() const		{ return m_count; }
	inline const Bt::Device &device(unsigned int i) const { return m_found[i].dev; }
	inline uint32_t	updated() const			{ return m_updated; }
	inline bool	done() const			{ return m_done; }
	void		clear_changes();

	/* BTstack's events, while scanning: GAP_EVENT_INQUIRY_RESULT,
	 * GAP_EVENT_INQUIRY_COMPLETE, HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE (also when not
	 * scanning, for a request still on) and GAP_EVENT_ADVERTISING_REPORT
	 */
	void		inquiry_result(const uint8_t *packet);
	void		inquiry_complete();
	void		name_result(const uint8_t *packet);
	void		advertising_report(const uint8_t *packet);

private:
	void		start_radio();
	void		round();
	Found *		get(const Bt::Address *addr, bool *is_new);
	void		changed(Found *f);

	Found		m_found[Bt::FOUND_MAX];
	unsigned int	m_count;
	bool		m_hci_up;
	bool		m_scanning;
	bool		m_inquiry;	/* an inquiry round is on */
	bool		m_name_request;	/* a remote name request is on */
	bool		m_done;		/* stopped on its own since the last poll */
	uint32_t	m_updated;	/* changed since the last poll, a bit per index */
};

extern Scanner g_scanner;

/* The connections of the remembered devices and of the device being paired: LE ones through
 * BTstack's whitelist, and both kinds going up and down. Only used with the lock held.
 */
class Connections {
public:
	/* Add an LE device to the whitelist, or remove it. BTstack connects to whichever
	 * shows up first, and stops connecting when the list is empty.
	 */
	void		le_watch(const Bt::Address *addr);
	void		le_unwatch(const Bt::Address *addr);

	/* Put the devices still wanted back in the whitelist, when HCI comes up and after
	 * an LE connection completes
	 */
	void		le_rearm();

	/* BTstack's events: GAP_SUBEVENT_LE_CONNECTION_COMPLETE and
	 * HCI_EVENT_DISCONNECTION_COMPLETE
	 */
	void		le_connection_complete(const uint8_t *packet);
	void		disconnection_complete(const uint8_t *packet);

	/* Go on to the HID service once an LE connection is encrypted, or drop it if it
	 * couldn't be. Called from the Security Manager's events.
	 */
	void		le_secured(hci_con_handle_t handle, bool ok);
};

extern Connections g_connections;

/* The remembered devices' HID connections, Classic (hid_host) and LE (hids_host): their HID
 * devices and their reports. Only used with the lock held.
 */
class Hid {
public:
	/* Claim a HID device for a remembered device, when its HID connection is up with
	 * its descriptor, or release it, when the connection is gone or the device forgotten
	 */
	void		live(Known *k, const uint8_t *desc, uint16_t len);
	void		dead(Known *k);

	/* BTstack's events: hid_host's (HCI_EVENT_HID_META) and hids_host's, the callback
	 * given to hids_host_connect()
	 */
	void		hid_event(const uint8_t *packet);
	static void	gatt_event(uint8_t packet_type, uint16_t channel, uint8_t *packet,
				   uint16_t size);
};

extern Hid g_hid;

/* The pairing of one device at a time, Classic or LE, from Bt::pair_start() until it is done,
 * fails or is cancelled. Only used with the lock held.
 */
class Pairing {
public:
	/* The device being paired, filled in by the connection and HID events as it goes */
	Bt::Device		dev;		/* with its name and kind from the scan */
	Bt::Address		scan_addr;	/* its address in the scan results */
	hci_con_handle_t	handle;		/* its connection, once up */
	uint16_t		cid;		/* its HID connection (hid_host/hids_host) */
	uint32_t		passkey;

	/* Set up the time to connect, from Bt::init() */
	void			init();

	/* Pair with the device at addr, from Bt::pair_start(), if no pairing is in
	 * progress
	 */
	void			start(const Bt::Address *addr);

	/* Cancel a pairing in progress, or go back to PAIR_IDLE after one, from
	 * Bt::pair_stop()
	 */
	void			stop();

	/* Return true while a pairing is in progress */
	bool			active() const;

	/* Return true while a Classic pairing of the device at bytes is in progress.
	 * Classic events give the address without a type, but Classic addresses have none.
	 */
	bool			active_classic(const bd_addr_t bytes) const;

	inline Bt::PairState	state() const		{ return m_state; }
	inline const char *	error() const		{ return m_error; }

	/* Move on to the next state, as the events come */
	void			set(Bt::PairState state);

	/* Fail the pairing, undoing what it left behind, with what to show */
	void			fail(const char *error);

	/* Remember the device, paired and connected. desc is its HID descriptor (LE), or
	 * nullptr (Classic, which gets it later).
	 */
	void			done(const uint8_t *desc, uint16_t desc_len);

	/* For the poll loop: whether the state changed since the last poll.
	 * clear_changes() starts the next poll's count.
	 */
	inline bool		changed() const		{ return m_changed; }
	inline void		clear_changes()		{ m_changed = false; }

	/* The Security Manager's events: LE pairing and encryption */
	static void		sm_event(uint8_t packet_type, uint16_t channel, uint8_t *packet,
					 uint16_t size);

private:
	void			drop();
	static void		timeout(btstack_timer_source_t *ts);

	Bt::PairState		m_state;
	const char *		m_error;
	btstack_timer_source_t	m_timer;	/* PAIR_CONNECT_MS */
	bool			m_changed;
};

extern Pairing g_pairing;

/* Whether Bluetooth is on (Bt::set_enabled()), with the lock held like the units. Off, no
 * device gets connected: le_watch() does nothing, and an LE connection that completes
 * anyway is dropped.
 */
extern bool g_on;

/* core.cpp */
bool same_addr(const Bt::Address *a, const Bt::Address *b);
bool is_le(const Bt::Address *addr);
bd_addr_type_t le_addr_type(const Bt::Address *addr);
Bt::AddrType bt_le_type(uint8_t type);
void set_addr(Bt::Address *addr, const bd_addr_t bytes, Bt::AddrType type);
const char *type_str(const Bt::Address *addr);
const char *addr_str(const Bt::Address *addr);
const char *error_text(uint8_t status);

/* Ask a connected Classic device for sniff mode at the pace's intervals (bt.h), if its
 * link is active, once its descriptor is in (hid.cpp). HCI_EVENT_MODE_CHANGE tells
 * whether it went.
 */
void pace_sniff(Known *k);

/* known.cpp */
Bt::Kind kind_from_descriptor(const uint8_t *desc, uint16_t len);

} /* namespace BtPico */

#endif /* __BT_PICO_H */
