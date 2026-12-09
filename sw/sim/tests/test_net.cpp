/*
 * The simulator's UDP sockets (sim/net_udp_sim.cpp): two on the host's
 * loopback. Each datagram must arrive whole in an Skb from the armed
 * queue, with its source, and a socket with none armed must count the
 * drop.
 */
#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <arpa/inet.h>

#include "tdl_common.h"
#include "tdl_core.h"
#include "tdl_timer.h"

#include "net/udp.h"
#include "net/skb.h"

#include "check.h"

int main()
{
	Tdl::Core::boot();

	SkbPool pool(8, 0);
	SkbQueues qa, qb;
	Net::Udp a, b;
	uint16_t pa = 40000 + getpid() % 10000, pb = pa + 1;
	uint32_t lo = htonl(INADDR_LOOPBACK);

	CHECK(a.open(pa) && b.open(pb));
	b.receive(&qb);
	a.receive(&qa);
	for (int i = 0; i < 2; i++)
		qb.armed.push(pool.alloc_rx());

	/* Three to b, which has two Skbs armed */
	for (int i = 0; i < 3; i++) {
		Skb *s = pool.alloc();

		s->reset(0);
		memset(s->put(100 + i), 'a' + i, 100 + i);
		a.send_to(lo, pb, s);
	}

	Tdl::TimeStamp end = Tdl::TimeStamp::timeout_ms(500);
	while (!end.reached() && b.stats()->rx + b.stats()->rx_no_skb < 3) {
		Net::Udp::poll_all();
		usleep(1000);
	}

	Skb *r1 = qb.received.pop(), *r2 = qb.received.pop();
	CHECK(r1 && r2 && !qb.received.pop());
	if (r1 && r2) {
		CHECK(r1->len() == 100 && r1->data()[0] == 'a' && r1->data()[99] == 'a');
		CHECK(r2->len() == 101 && r2->data()[100] == 'b');
		CHECK(r1->src_ip == lo && r1->src_port == pa);
		r1->free();
		r2->free();
	}
	CHECK(a.stats()->tx == 3 && b.stats()->rx == 2 && b.stats()->rx_no_skb == 1);
	a.close();
	b.close();
	CHECK(pool.available() == 8);
	printf("  UDP on the loopback: 2 datagrams in Skbs, 1 dropped with none armed\n");
	return test_result();
}
