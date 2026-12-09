#ifndef __NET_LWIP_HOOKS_H
#define __NET_LWIP_HOOKS_H

/*
 * lwIP's hooks (lwipopts.h's LWIP_HOOK_FILENAME), which lwIP's sources include where err_t
 * and struct pbuf exist
 */

#include "lwip/err.h"

struct pbuf;
struct netif;

#ifdef __cplusplus
extern "C" {
#endif

/* An Ethernet frame of a type lwIP doesn't know, its payload at the Ethernet header
 * (net/appletalk/eth_dev_pico.cpp). Return ERR_OK when the hook keeps the frame: it
 * frees the pbuf then.
 */
err_t net_appletalk_input(struct pbuf *p, struct netif *netif);

#ifdef __cplusplus
}
#endif

#endif /* __NET_LWIP_HOOKS_H */
