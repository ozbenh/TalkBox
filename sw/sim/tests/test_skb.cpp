/*
 * Network buffers (net/skb.h): headers in front and off again, the pool's reserve, and Skbs
 * that another thread frees while the owner allocates.
 */
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "tdl_core.h"
#include "net/skb.h"

#include "check.h"

static void test_headers()
{
	SkbPool pool(1, 0);
	Skb *skb = pool.alloc();

	CHECK(skb && skb->len() == 0 && skb->pool() == &pool);
	skb->reset(32);
	memcpy(skb->put(5), "\x05\x80\x01\x00\x07", 5);
	CHECK(skb->len() == 5 && skb->headroom() == 32);
	CHECK(skb->tailroom() == Skb::SIZE - 37);

	uint8_t *h = skb->push(14);
	CHECK(h == skb->data() && skb->len() == 19 && skb->headroom() == 18);
	CHECK(skb->data()[14] == 0x05);
	skb->pull(14);
	CHECK(skb->len() == 5 && skb->data()[1] == 0x80);
	skb->trim(3);
	CHECK(skb->len() == 3);
	skb->trim(10);
	CHECK(skb->len() == 3);
	skb->free();
	CHECK(pool.available() == 1);
	printf("  headers: push, pull, put, trim\n");
}

static void test_reserve()
{
	SkbPool pool(4, 2);
	std::vector<Skb *> got;
	Skb *skb;

	while ((skb = pool.alloc_rx()))
		got.push_back(skb);
	CHECK(got.size() == 2 && pool.available() == 2);
	while ((skb = pool.alloc()))
		got.push_back(skb);
	CHECK(got.size() == 4 && pool.available() == 0);
	for (Skb *s : got)
		s->free();
	CHECK(pool.available() == 4);
	printf("  reserve: 2 of 4 for receiving, all 4 for building\n");
}

/* The owner allocates and hands Skbs to another thread, which frees them */
static void test_threads()
{
	static const unsigned int COUNT = 8, ROUNDS = 100000;
	SkbPool pool(COUNT, 0);
	SkbQueue to_other;
	std::atomic<bool> stop(false);
	unsigned int sent = 0;

	std::thread other([&]() {
		while (!stop.load()) {
			Skb *skb = to_other.pop();
			if (skb)
				skb->free();
		}
		Skb *skb;
		while ((skb = to_other.pop()))
			skb->free();
	});
	while (sent < ROUNDS) {
		Skb *skb = pool.alloc();
		if (!skb)
			continue;
		skb->put(1)[0] = sent;
		to_other.push(skb);
		sent++;
	}
	stop.store(true);
	other.join();
	CHECK(pool.available() == COUNT);
	printf("  threads: %u Skbs through another thread and back\n", sent);
}

int main()
{
	Tdl::Core::boot();
	test_headers();
	test_reserve();
	test_threads();
	return test_result();
}
