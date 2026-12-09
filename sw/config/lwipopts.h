#ifndef __LWIPOPTS_H
#define __LWIPOPTS_H

/*
 * lwIP's options, for pico_cyw43_arch_lwip_threadsafe_background: no OS, IPv4, UDP with
 * DHCP and IGMP, no TCP, no DNS. lwIP runs in the CYW43's async context, with BTstack and
 * the Wi-Fi driver.
 *
 * The LToUDP bridge and the NAT need UDP, and IGMP for the bridge's multicast group. The
 * NAT's AppleTalk frames come through the unknown protocol hook
 * (net/appletalk/eth_dev_pico.cpp).
 */

#define NO_SYS				1
#define LWIP_SOCKET			0
#define LWIP_NETCONN			0

/* lwIP's own heap and pools, not the C library's */
#define MEM_LIBC_MALLOC			0
#define MEM_ALIGNMENT			4
#define MEM_SIZE			4000
#define PBUF_POOL_SIZE			16
#define MEMP_NUM_ARP_QUEUE		10

#define LWIP_IPV4			1
#define LWIP_IPV6			0
#define LWIP_ARP			1
#define LWIP_ETHERNET			1
#define LWIP_ICMP			1
#define LWIP_RAW			0
#define LWIP_UDP			1
#define LWIP_TCP			0
#define LWIP_DNS			0
#define LWIP_DHCP			1
#define LWIP_IGMP			1

/* The driver's join, leave and DHCP need these */
#define LWIP_NETIF_STATUS_CALLBACK	1
#define LWIP_NETIF_LINK_CALLBACK	1
#define LWIP_NETIF_HOSTNAME		1
#define LWIP_NETIF_TX_SINGLE_PBUF	1

/* No address conflict check after DHCP: it costs seconds at each join */
#define DHCP_DOES_ARP_CHECK		0
#define LWIP_DHCP_DOES_ACD_CHECK	0

#define LWIP_CHKSUM_ALGORITHM		3

/* EtherTalk Phase 2 frames are 802.3: lwIP knows no type for them, so they reach this hook */
#define LWIP_HOOK_FILENAME		"net_lwip_hooks.h"
#define LWIP_HOOK_UNKNOWN_ETH_PROTOCOL(p, netif)	net_appletalk_input(p, netif)

/* The pool's buffers stay at the default, about 592 bytes: a 621-byte AppleTalk frame
 * arrives as a chain of two, which the hook copies out at once
 */

#define LWIP_STATS			0
#define LWIP_STATS_DISPLAY		0

#endif /* __LWIPOPTS_H */
