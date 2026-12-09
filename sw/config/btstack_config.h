#ifndef _BTSTACK_CONFIG_H
#define _BTSTACK_CONFIG_H

/*
 * BTstack configuration for TalkBox: host for Bluetooth keyboards and
 * mice, both Classic (BR/EDR HID) and BLE (HID over GATT). Sized for four
 * devices connected at the same time, of either kind (BT_HID_DEVICES in
 * bt_pico/core.cpp).
 */

/* Features. ENABLE_CLASSIC and ENABLE_BLE come from linking
 * pico_btstack_classic and pico_btstack_ble.
 */
#define ENABLE_LE_CENTRAL
#define ENABLE_LE_SECURE_CONNECTIONS
/* LE devices that use private addresses: resolved to their identity
 * address, which is what TalkBox remembers and connects to
 */
#define ENABLE_LE_PRIVACY_ADDRESS_RESOLUTION
#define ENABLE_MICRO_ECC_FOR_LE_SECURE_CONNECTIONS
#define ENABLE_SOFTWARE_AES128
#define ENABLE_LOG_ERROR
/* With the packet dump (TALKBOX_BT_DUMP in CMakeLists.txt), BTstack's
 * info log too
 */
#ifdef TALKBOX_BT_DUMP
#define ENABLE_LOG_INFO
#endif
#define ENABLE_PRINTF_HEXDUMP	/* The SDK always builds hci_dump_embedded_stdout.c */

/* Platform */
#define HAVE_EMBEDDED_TIME_MS
#define HAVE_ASSERT

/* Required by the CYW43 HCI transport */
#define HCI_OUTGOING_PRE_BUFFER_SIZE		4
#define HCI_ACL_CHUNK_SIZE_ALIGNMENT		4
#define HCI_ACL_PAYLOAD_SIZE			(1691 + 4)

/* Static memory pools: four devices. Without a free connection, BTstack refuses a
 * device that calls with "limited resources" (0x0d), and each connection costs about
 * 3.7 KB, mostly its receive buffer.
 */
#define MAX_NR_HCI_CONNECTIONS			4
#define MAX_NR_L2CAP_SERVICES			2
#define MAX_NR_L2CAP_CHANNELS			9	/* HID control + interrupt per device, SDP */
#define MAX_NR_HID_HOST_CONNECTIONS		4
#define MAX_NR_HIDS_HOSTS			4
#define MAX_NR_GATT_CLIENTS			4
#define MAX_NR_SM_LOOKUP_ENTRIES		3
/* LE connections are made through the whitelist: every remembered
 * device (Bt::KNOWN_MAX in bt.h), and the one being paired
 */
#define MAX_NR_WHITELIST_ENTRIES		9
#define MAX_NR_LE_DEVICE_DB_ENTRIES		8
#define MAX_NR_CONTROLLER_ACL_BUFFERS		3
#define MAX_ATT_DB_SIZE				512	/* att_db_util.c is always built */

/* Pairing keys kept in flash (pico_btstack_flash_bank): as many as
 * remembered devices (Bt::KNOWN_MAX in bt.h). With fewer, BTstack drops
 * the oldest keys, and a device still remembered can't connect back.
 */
#define NVM_NUM_LINK_KEYS			8
#define NVM_NUM_DEVICE_DB_ENTRIES		8

#endif /* _BTSTACK_CONFIG_H */
