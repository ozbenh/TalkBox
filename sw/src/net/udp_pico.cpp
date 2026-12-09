/*
 * UDP sockets on the Pico W's Wi-Fi (udp.h), on lwIP's raw API.
 *
 * lwIP calls udp_received() in the CYW43's async context. It copies the
 * datagram into an armed Skb at once and frees the pbuf. The send side
 * runs from the poll loop, under lwIP's lock.
 */
#include <cstring>

#include "pico/cyw43_arch.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "lwip/igmp.h"

#include "udp.h"
#include "wifi.h"

static void udp_received(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr,
			 u16_t port)
{
	Net::Udp *u = static_cast<Net::Udp *>(arg);
	SkbQueues *q = u->m_queues;

	if (!q) {
		pbuf_free(p);
		return;
	}
	if (p->tot_len > Skb::SIZE) {
		u->m_stats.rx_too_long++;
	} else if (Skb *skb = q->armed.pop()) {
		skb->reset(0);
		pbuf_copy_partial(p, skb->put(p->tot_len), p->tot_len, 0);
		skb->src_ip = ip4_addr_get_u32(ip_2_ip4(addr));
		skb->src_port = port;
		u->m_stats.rx++;
		q->received.push(skb);
	} else {
		u->m_stats.rx_no_skb++;
	}
	pbuf_free(p);
}

Net::Udp::Udp() : m_impl(nullptr), m_queues(nullptr), m_stats()
{
}

Net::Udp::~Udp()
{
	close();
}

bool Net::Udp::open(uint16_t port)
{
	cyw43_arch_lwip_begin();

	struct udp_pcb *pcb = udp_new();

	if (pcb && udp_bind(pcb, IP_ADDR_ANY, port) != ERR_OK) {
		udp_remove(pcb);
		pcb = nullptr;
	}
	if (pcb)
		udp_recv(pcb, udp_received, this);
	m_impl = pcb;
	cyw43_arch_lwip_end();
	return pcb;
}

bool Net::Udp::join_group(uint32_t group)
{
	ip4_addr_t g;

	ip4_addr_set_u32(&g, group);
	cyw43_arch_lwip_begin();
	err_t err = igmp_joingroup(IP4_ADDR_ANY4, &g);
	cyw43_arch_lwip_end();
	return err == ERR_OK;
}

void Net::Udp::receive(SkbQueues *q)
{
	cyw43_arch_lwip_begin();
	m_queues = q;
	cyw43_arch_lwip_end();
}

void Net::Udp::send_to(uint32_t ip, uint16_t port, Skb *skb)
{
	struct udp_pcb *pcb = static_cast<struct udp_pcb *>(m_impl);
	err_t err = ERR_CONN;

	if (pcb && Wifi::state() == Wifi::State_Up) {
		cyw43_arch_lwip_begin();

		struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, skb->len(), PBUF_RAM);

		if (p) {
			ip_addr_t a;

			memcpy(p->payload, skb->data(), skb->len());
			ip_addr_set_ip4_u32(&a, ip);
			err = udp_sendto(pcb, p, &a, port);
			pbuf_free(p);
		} else {
			err = ERR_MEM;
		}
		cyw43_arch_lwip_end();
	}
	if (err != ERR_OK) {
		m_stats.tx_errors++;
		skb->status = Skb::Status_NoRoute;
	} else {
		m_stats.tx++;
		skb->status = Skb::Status_Sent;
	}
	skb->free();
}

void Net::Udp::close()
{
	struct udp_pcb *pcb = static_cast<struct udp_pcb *>(m_impl);

	if (!pcb)
		return;
	cyw43_arch_lwip_begin();
	udp_remove(pcb);
	m_impl = nullptr;
	m_queues = nullptr;
	cyw43_arch_lwip_end();
}

void Net::Udp::poll_all()
{
}
