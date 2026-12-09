/*
 * The fixed-size hash table (tdl_simple_hash_table.h): adding, finding and removing against a
 * std::map, with keys in runs and slots that wrap around, the limit of MAX keys, and the
 * slots a lookup reads.
 */
#include <cstdio>
#include <cstdlib>
#include <map>

#include "tdl_simple_hash_table.h"

#include "check.h"

struct Addr {
	uint32_t	ip;
	uint16_t	port;
};

/* Check that table holds exactly the entries of ref */
template <typename T>
static void check_same(T &table, const std::map<uint32_t, uint32_t> &ref)
{
	unsigned int n = 0;

	CHECK(table.count() == ref.size());
	for (auto &e : ref) {
		uint32_t *v = table.find(e.first);
		CHECK(v && *v == e.second);
	}
	table.for_each([&](uint32_t key, uint32_t &value) {
		CHECK(ref.count(key) && ref.at(key) == value);
		n++;
	});
	CHECK(n == ref.size());
}

static void test_basic()
{
	Tdl::SimpleHashTable<Addr, 32> t;
	bool added;

	CHECK(t.count() == 0 && !t.find(7));
	Addr *a = t.insert(7, &added);
	CHECK(a && added && a->ip == 0 && a->port == 0);
	a->ip = 0x0a000001;
	a->port = 1954;
	CHECK(t.insert(7, &added) == a && !added);
	CHECK(t.find(7)->port == 1954 && t.count() == 1);
	CHECK(!t.remove(8));
	CHECK(t.remove(7) && !t.find(7) && t.count() == 0);
	printf("  basic: insert, find, remove, an IP address and a port per node\n");
}

/* Fill T to MAX, which must be max, see insert() fail, and make room */
template <typename T>
static void test_full(const char *what, unsigned int max)
{
	T t;

	CHECK(t.MAX == max);
	for (uint32_t k = 1; k <= t.MAX; k++)
		*t.insert(k) = k * 10;
	CHECK(t.count() == max);
	CHECK(!t.insert(1000));
	CHECK(t.insert(5) && *t.find(5) == 50);
	CHECK(t.remove(5));
	CHECK(t.insert(1000));
	for (uint32_t k = 1; k <= max; k++)
		CHECK(k == 5 ? !t.find(k) : *t.find(k) == k * 10);
	printf("  full: %s, %u keys, then insert() fails until a remove\n", what, max);
}

/* Random adds and removes on a small table, against a std::map: the slots wrap around
 * often, and remove() moves entries back across the end
 */
template <unsigned int SLOTS>
static void test_random(uint32_t range, unsigned int rounds)
{
	Tdl::SimpleHashTable<uint32_t, SLOTS> t;
	std::map<uint32_t, uint32_t> ref;

	srand(SLOTS * 7 + range);
	for (unsigned int r = 0; r < rounds; r++) {
		uint32_t key = 1 + rand() % range;
		uint32_t *v;

		switch (rand() % 4) {
		case 0:
		case 1:
			v = t.insert(key);
			if (ref.count(key) || ref.size() < t.MAX) {
				CHECK(v);
				*v = r;
				ref[key] = r;
			} else {
				CHECK(!v);
			}
			break;
		case 2:
			CHECK(t.remove(key) == (ref.erase(key) == 1));
			break;
		case 3:
			/* Aging: remove the entries written before some round */
			if (rand() % 16 == 0) {
				uint32_t before = r - rand() % 64;
				t.remove_if([&](uint32_t, uint32_t &value) {
					return value < before;
				});
				for (auto it = ref.begin(); it != ref.end();) {
					if (it->second < before)
						it = ref.erase(it);
					else
						++it;
				}
			}
			break;
		}
		check_same(t, ref);
	}
	printf("  random: %u slots, keys 1-%u, %u rounds against std::map\n", SLOTS,
	       (unsigned int)range, rounds);
}

/* Measure the slots that a lookup of each key reads, with the table's hash and linear
 * probing redone here, for n keys from key(0..n-1) in SLOTS slots
 */
template <unsigned int SLOTS, typename K>
static void probes(const char *what, unsigned int n, K key)
{
	static const unsigned int BITS = __builtin_ctz(SLOTS);
	uint32_t slots[SLOTS] = {};
	unsigned int sum = 0, longest = 0;

	for (unsigned int k = 0; k < n; k++) {
		uint32_t i = (key(k) * 2654435769u) >> (32 - BITS);
		unsigned int reads = 1;

		while (slots[i]) {
			i = (i + 1) & (SLOTS - 1);
			reads++;
		}
		slots[i] = key(k);
		sum += reads;
		longest = reads > longest ? reads : longest;
	}
	printf("  probes: %s, %u keys in %u slots: %.2f slots a lookup, at most %u\n", what, n,
	       SLOTS, (double)sum / n, longest);
	CHECK((double)sum / n < 2.5);
}

static void test_probes()
{
	probes<32>("node IDs 1-16", 16, [](unsigned int k) { return 1u + k; });
	probes<32>("node IDs 1-24", 24, [](unsigned int k) { return 1u + k; });
	probes<32>("server node IDs 128-151", 24, [](unsigned int k) { return 128u + k; });
	probes<64>("nodes 1-12 on networks 1000-3", 48,
		   [](unsigned int k) { return (1000u + k / 12) << 8 | (1 + k % 12); });
	probes<64>("nodes 1-48 on network 65280", 48,
		   [](unsigned int k) { return 65280u << 8 | (1 + k); });
	probes<64>("nodes 1-60 on network 65280, full", 60,
		   [](unsigned int k) { return 65280u << 8 | (1 + k); });
	probes<64>("nodes 1-12 on networks 1000-4, full", 60,
		   [](unsigned int k) { return (1000u + k / 12) << 8 | (1 + k % 12); });
	probes<64>("random addresses", 48, [](unsigned int k) {
		return (uint32_t)((1000 + (k * 7919) % 4000) << 8 | (1 + (k * 31) % 253));
	});
}

int main()
{
	printf("test_simple_hash_table\n");
	test_basic();
	test_full<Tdl::SimpleHashTable<uint32_t, 8>>("8 slots", 7);
	test_full<Tdl::SimpleHashTable<uint32_t, 16>>("16 slots", 15);
	test_full<Tdl::SimpleHashTable<uint32_t, 64>>("64 slots", 60);
	test_full<Tdl::SimpleHashTable<uint32_t, 64, 1>>("64 slots, 1 spare", 63);
	test_full<Tdl::SimpleHashTable<uint32_t, 64, 8>>("64 slots, 8 spare", 56);
	test_random<8>(20, 20000);
	test_random<16>(40, 20000);
	test_random<64>(300, 20000);
	test_probes();
	return test_result();
}
