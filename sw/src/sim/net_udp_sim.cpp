/*
 * UDP sockets in the simulator (net/udp.h), on the host's sockets, so that the simulated
 * TalkBox can reach a real LToUDP network, Snow's for one.
 *
 * Each socket is non-blocking, and allows others on the same port (SO_REUSEPORT), as
 * LToUDP programs on one host share port 1954. A group's datagrams loop back to the host,
 * so this host's other LToUDP programs hear the simulator, and the simulator hears its
 * own (LToUDP's sender ID tells them apart). poll_all() reads every open socket.
 */
#include <cerrno>
#include <cstdio>
#include <cstring>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "net/udp.h"
#include "log_subsystems.h"

static const unsigned int SOCKETS_MAX = 8;

/* The open sockets, for poll_all() */
static Net::Udp *s_socks[SOCKETS_MAX];

/* m_impl holds the socket plus one, so that nullptr means none */
static inline int fd_of(const Net::Udp *u)
{
	return (int)(intptr_t)u->m_impl - 1;
}

static void read_all(Net::Udp *u)
{
	int fd = fd_of(u);
	uint8_t buf[Skb::SIZE + 1];

	for (;;) {
		struct sockaddr_in from;
		socklen_t flen = sizeof(from);
		ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &flen);

		if (n < 0)
			return;
		if ((size_t)n > Skb::SIZE) {
			u->m_stats.rx_too_long++;
			continue;
		}

		Skb *skb = u->m_queues->armed.pop();

		if (!skb) {
			u->m_stats.rx_no_skb++;
			continue;
		}
		skb->reset(0);
		memcpy(skb->put(n), buf, n);
		skb->src_ip = from.sin_addr.s_addr;
		skb->src_port = ntohs(from.sin_port);
		u->m_stats.rx++;
		u->m_queues->received.push(skb);
	}
}

void Net::Udp::poll_all()
{
	for (Net::Udp *u : s_socks)
		if (u && u->m_queues)
			read_all(u);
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
	Net::Udp **slot = nullptr;

	for (Net::Udp *&s : s_socks)
		if (!s) {
			slot = &s;
			break;
		}
	if (!slot) {
		tlog_alert(LogSub_Net, "UDP port %u: no free socket", port);
		return false;
	}

	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	int one = 1;
	struct sockaddr_in a;

	if (fd < 0)
		return false;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons(port);
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0 ||
	    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK) < 0) {
		tlog_alert(LogSub_Net, "UDP port %u: %s", port, strerror(errno));
		::close(fd);
		return false;
	}
	m_impl = (void *)(intptr_t)(fd + 1);
	*slot = this;
	return true;
}

bool Net::Udp::join_group(uint32_t group)
{
	int fd = fd_of(this);
	struct ip_mreq m;
	unsigned char loop = 1;

	if (fd < 0)
		return false;
	m.imr_multiaddr.s_addr = group;
	m.imr_interface.s_addr = htonl(INADDR_ANY);
	setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));
	if (setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof(m)) < 0) {
		tlog_alert(LogSub_Net, "joining a group: %s", strerror(errno));
		return false;
	}
	return true;
}

void Net::Udp::receive(SkbQueues *q)
{
	m_queues = q;
}

void Net::Udp::send_to(uint32_t ip, uint16_t port, Skb *skb)
{
	int fd = fd_of(this);
	struct sockaddr_in a;

	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons(port);
	a.sin_addr.s_addr = ip;
	if (fd < 0 || sendto(fd, skb->data(), skb->len(), 0, (struct sockaddr *)&a,
			     sizeof(a)) != (ssize_t)skb->len()) {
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
	int fd = fd_of(this);

	if (fd < 0)
		return;
	for (Net::Udp *&s : s_socks)
		if (s == this)
			s = nullptr;
	::close(fd);
	m_impl = nullptr;
	m_queues = nullptr;
}
