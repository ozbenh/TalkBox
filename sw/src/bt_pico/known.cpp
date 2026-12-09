/*
 * Bluetooth on the Pico: the remembered devices, kept in the TLV store (bt_pico.h)
 */
#include "btstack_tlv.h"

#include "bt_pico.h"

/* Remembered device i is kept in the TLV store under this tag + i */
#define TLV_TAG_KNOWN		(('T' << 24) | ('B' << 16) | ('K' << 8))

namespace BtPico {

/* What is kept in flash for a remembered device. The kind's byte also holds the device's
 * flags, in the bits Bt::Kind doesn't use: a record written before a flag existed reads
 * with the flag clear.
 */
struct KnownRecord {
	uint8_t		addr[6];
	uint8_t		type;		/* Bt::AddrType */
	uint8_t		kind;		/* Bt::Kind, and the flags below */
	char		name[32];
};

#define KNOWN_KIND_MASK		0x7f
#define KNOWN_KEPT_OFF		0x80	/* Known::kept_off */

/* A device's kind from its HID descriptor (HidDevice::parse_descriptors()),
 * for devices whose scan didn't say
 */
Bt::Kind kind_from_descriptor(const uint8_t *desc, uint16_t len)
{
	uint8_t roles = HidDevice::parse_descriptors(desc, len);
	bool kbd = roles & HidDevice::ROLE_KEYBOARD, mouse = roles & HidDevice::ROLE_MOUSE;

	if (kbd && mouse)
		return Bt::KIND_COMBO;
	return kbd ? Bt::KIND_KEYBOARD : mouse ? Bt::KIND_MOUSE : Bt::KIND_UNKNOWN;
}

KnownList g_known;

Known *KnownList::find(const Bt::Address *addr)
{
	for (Known &k : *this)
		if (same_addr(&k.dev.addr, addr))
			return &k;
	return nullptr;
}

Known *KnownList::find_classic(const bd_addr_t bytes)
{
	Bt::Address addr;

	set_addr(&addr, bytes, Bt::ADDR_CLASSIC);
	return find(&addr);
}

Known *KnownList::find_cid(uint16_t cid, bool le)
{
	for (Known &k : *this)
		if (k.cid && k.cid == cid && is_le(&k.dev.addr) == le)
			return &k;
	return nullptr;
}

Known *KnownList::find_handle(hci_con_handle_t handle)
{
	for (Known &k : *this)
		if (k.handle == handle)
			return &k;
	return nullptr;
}

Known *KnownList::add()
{
	Known *k;

	if (m_count == Bt::KNOWN_MAX)
		return nullptr;
	k = &m_devices[m_count++];
	k->hid = nullptr;
	return k;
}

void KnownList::remove(Known *k)
{
	memmove(k, k + 1, (end() - k - 1) * sizeof(*k));
	m_count--;
}

/* One tag per device, the tags after the last device deleted */
void KnownList::save()
{
	const btstack_tlv_t *tlv;
	void *ctx;

	m_changed = true;
	btstack_tlv_get_instance(&tlv, &ctx);
	if (!tlv)
		return;
	for (unsigned int i = 0; i < Bt::KNOWN_MAX; i++) {
		if (i >= m_count) {
			tlv->delete_tag(ctx, TLV_TAG_KNOWN + i);
			continue;
		}

		const Bt::Device *d = &m_devices[i].dev;
		KnownRecord r;

		memset(&r, 0, sizeof(r));
		memcpy(r.addr, d->addr.bytes, sizeof(r.addr));
		r.type = d->addr.type;
		r.kind = d->kind | (m_devices[i].kept_off ? KNOWN_KEPT_OFF : 0);
		memcpy(r.name, d->name, sizeof(r.name));
		tlv->store_tag(ctx, TLV_TAG_KNOWN + i, (const uint8_t *)&r, sizeof(r));
	}
}

void KnownList::load()
{
	const btstack_tlv_t *tlv;
	void *ctx;

	m_count = 0;
	btstack_tlv_get_instance(&tlv, &ctx);
	if (!tlv)
		return;
	for (unsigned int i = 0; i < Bt::KNOWN_MAX; i++) {
		KnownRecord r;

		if (tlv->get_tag(ctx, TLV_TAG_KNOWN + i, (uint8_t *)&r, sizeof(r)) != sizeof(r))
			break;

		Known *k = &m_devices[m_count++];

		memset(k, 0, sizeof(*k));
		set_addr(&k->dev.addr, r.addr, (Bt::AddrType)r.type);
		memcpy(k->dev.name, r.name, sizeof(k->dev.name));
		k->dev.name[sizeof(k->dev.name) - 1] = 0;
		k->dev.kind = (Bt::Kind)(r.kind & KNOWN_KIND_MASK);
		k->kept_off = r.kind & KNOWN_KEPT_OFF;
		k->dev.paired = true;
		k->handle = HCI_CON_HANDLE_INVALID;
	}
}

void KnownList::set_kind(Known *k, const uint8_t *desc, uint16_t len)
{
	if (k->dev.kind != Bt::KIND_UNKNOWN || !desc)
		return;
	k->dev.kind = kind_from_descriptor(desc, len);
	if (k->dev.kind != Bt::KIND_UNKNOWN) {
		save();
		m_conn_changed = true;		/* the main screen's icons */
	}
}

void KnownList::set_connected(Known *k, bool connected)
{
	if (k->dev.connected != connected) {
		k->dev.connected = connected;
		m_conn_changed = true;
	}
	if (connected)
		set_connecting(k, false);
}

void KnownList::set_connecting(Known *k, bool connecting)
{
	if (k->dev.connecting != connecting) {
		k->dev.connecting = connecting;
		m_conn_changed = true;
	}
}

} /* namespace BtPico */
