/*
 * The shared ring (tdl_shared_ring.h) and the log on it (tdl_log.h): records that wrap
 * around the buffer's end, the oldest dropped for new ones, readers that fall behind, and
 * producers on several threads against a reader checking every record it gets.
 */
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>

#include "tdl_shared_ring.h"
#include "tdl_log.h"

#include "check.h"

using namespace Tdl;

/* Push a record of len bytes, each one v */
static bool push_fill(SharedRing *r, unsigned int len, uint8_t v)
{
	uint8_t b[256];

	memset(b, v, len);
	return r->push(b, len, nullptr, 0);
}

/* Read a record and check that it's len bytes of v */
static bool read_fill(SharedRing *r, SharedRing::Cursor *c, unsigned int len, uint8_t v,
		      uint32_t *lost)
{
	uint8_t b[256];

	if (r->read(c, b, sizeof(b), lost) != (int)len)
		return false;
	for (unsigned int i = 0; i < len; i++)
		if (b[i] != v)
			return false;
	return true;
}

static void test_basic()
{
	alignas(4) static uint8_t buf[256];
	SharedRing r(buf, sizeof(buf));
	SharedRing::Cursor c;
	uint32_t lost = 0;
	uint8_t b[8];

	r.cursor_head(&c);
	CHECK(r.read(&c, b, sizeof(b), &lost) == -1);
	CHECK(r.max_len() == 256 / 4 - 8);
	CHECK(!push_fill(&r, r.max_len() + 1, 1));

	/* Two parts make one record */
	CHECK(r.push("ab", 2, "cde", 3));
	CHECK(r.read(&c, b, sizeof(b), &lost) == 5 && !memcmp(b, "abcde", 5));
	CHECK(r.read(&c, b, sizeof(b), &lost) == -1 && !lost);

	/* A short buffer gets the start, and the whole length */
	CHECK(r.push("abcdef", 6, nullptr, 0));
	CHECK(r.read(&c, b, 2, &lost) == 6 && !memcmp(b, "ab", 2));

	/* Many rounds of records of 1 to 56 bytes, each read at once: every one comes
	 * back whole, across the wraps
	 */
	for (unsigned int i = 0; i < 1000; i++) {
		unsigned int len = 1 + i % r.max_len();

		CHECK(push_fill(&r, len, (uint8_t)i));
		CHECK(read_fill(&r, &c, len, (uint8_t)i, &lost));
	}
	CHECK(!lost && r.refused() == 0);
}

static void test_drop()
{
	alignas(4) static uint8_t buf[256];
	SharedRing r(buf, sizeof(buf));
	SharedRing::Cursor c, late;
	uint32_t lost = 0;

	r.cursor_head(&c);
	r.cursor_tail(&late);

	/* 24-byte records (32 with the header): 8 fill the ring, the 9th drops the first */
	for (unsigned int i = 0; i < 9; i++)
		CHECK(push_fill(&r, 24, (uint8_t)i));
	CHECK(read_fill(&r, &c, 24, 1, &lost) && lost == 1);
	lost = 0;

	/* 20 more: the reader at record 2 lost them up to the newest 8 */
	for (unsigned int i = 9; i < 29; i++)
		CHECK(push_fill(&r, 24, (uint8_t)i));
	CHECK(read_fill(&r, &c, 24, 21, &lost) && lost == 19);
	for (unsigned int i = 22; i < 29; i++)
		CHECK(read_fill(&r, &c, 24, (uint8_t)i, &lost));
	uint8_t b[32];
	CHECK(r.read(&c, b, sizeof(b), &lost) == -1);

	/* A cursor made empty sees the oldest left, after its gap */
	lost = 0;
	CHECK(read_fill(&r, &late, 24, 21, &lost) && lost == 21);

	/* A record that leaves too little room at the end: a wrap marker, then the
	 * record at the beginning, with the records under both dropped
	 */
	SharedRing r2(buf, sizeof(buf));
	r2.cursor_head(&c);
	lost = 0;
	CHECK(push_fill(&r2, 52, 1));		/* 60 bytes: 0-59 */
	CHECK(push_fill(&r2, 52, 2));		/* 60-119 */
	CHECK(push_fill(&r2, 52, 3));		/* 120-179 */
	CHECK(push_fill(&r2, 52, 4));		/* 180-239 */
	CHECK(push_fill(&r2, 52, 5));		/* 16 left: wrap, drops 1 */
	CHECK(read_fill(&r2, &c, 52, 2, &lost) && lost == 1);
	CHECK(read_fill(&r2, &c, 52, 3, &lost));
	CHECK(read_fill(&r2, &c, 52, 4, &lost));
	CHECK(read_fill(&r2, &c, 52, 5, &lost));
	CHECK(r2.read(&c, b, sizeof(b), &lost) == -1 && lost == 1);

	/* Then the wrap marker at the head is dropped too, with a cursor at the head */
	r2.cursor_head(&late);
	for (unsigned int i = 6; i < 12; i++)
		CHECK(push_fill(&r2, 52, (uint8_t)i));
	lost = 0;
	CHECK(read_fill(&r2, &late, 52, 8, &lost) && lost == 6);
}

/* Producers on threads, each pushing records of its number and a count, with lengths that
 * vary up to max_words words; one reader checks that each producer's counts only go up and
 * that every record is whole. Every record pushed is either read, or counted as lost or
 * refused. A tiny ring goes round while a producer copies, and refuses records.
 */
static void test_threads(unsigned int size, unsigned int max_words)
{
	static const unsigned int PRODUCERS = 4, EACH = 200000;
	alignas(4) static uint8_t buf[4096];
	SharedRing r(buf, size);
	std::atomic<unsigned int> running(PRODUCERS);
	std::thread t[PRODUCERS];
	SharedRing::Cursor c;
	uint32_t lost = 0, got = 0, last[PRODUCERS], bad = 0;

	memset(last, 0, sizeof(last));
	r.cursor_head(&c);
	for (unsigned int p = 0; p < PRODUCERS; p++)
		t[p] = std::thread([&r, &running, p, max_words]() {
			uint32_t rec[16];

			for (uint32_t i = 1; i <= EACH; i++) {
				unsigned int words = 2 + i % (max_words - 1);

				rec[0] = p;
				for (unsigned int w = 1; w < words; w++)
					rec[w] = i;
				r.push(rec, 4, rec + 1, (words - 1) * 4);
			}
			running--;
		});

	for (;;) {
		uint32_t rec[16];
		bool done = !running;
		int len = r.read(&c, rec, sizeof(rec), &lost);

		if (len < 0) {
			if (done)
				break;
			continue;
		}
		got++;
		if (len < 8 || len % 4 || rec[0] >= PRODUCERS) {
			bad++;
			continue;
		}
		for (unsigned int w = 2; w < (unsigned int)len / 4; w++)
			if (rec[w] != rec[1])
				bad++;
		if (rec[1] <= last[rec[0]] ||
		    (unsigned int)len / 4 != 2 + rec[1] % (max_words - 1))
			bad++;
		last[rec[0]] = rec[1];
	}
	for (unsigned int p = 0; p < PRODUCERS; p++)
		t[p].join();
	CHECK(!bad);
	CHECK(got + lost + r.refused() == PRODUCERS * EACH);
	printf("threads, %u-byte ring: %u read, %u lost, %u refused\n", size, got, lost,
	       r.refused());
}

static void test_log()
{
	alignas(4) static uint8_t buf[1024];
	static const char *const names[] = { "sys", "nat" };
	char line[Log::LINE_MAX_LEN];
	unsigned int n;
	int calls = 0;

	/* Nothing before init(), and the arguments aren't evaluated */
	tlog_info(1, "x %d", calls++);
	CHECK(calls == 0);

	Log::init(names, 2, buf, sizeof(buf));
	Log::Reader rd(true);

	tlog_info(1, "slot %u", 3);
	tlog_debug(1, "not shown %d", calls++);
	CHECK(calls == 0);
	n = rd.next(line, sizeof(line));
	CHECK(n > 0 && line[n - 1] == '\n');
	CHECK(!strncmp(line, "[nat]    ", 9) && strstr(line, " slot 3\n"));
	CHECK(rd.next(line, sizeof(line)) == 0);

	Log::set_level(1, Log::Level_Debug);
	tlog_debug(1, "shown %d", calls++);
	CHECK(calls == 1);
	n = rd.next(line, sizeof(line));
	CHECK(n > 0 && strstr(line, " shown 0\n"));

	/* A long text is cut, and its line still ends with a newline */
	char big[300];
	memset(big, 'x', sizeof(big) - 1);
	big[sizeof(big) - 1] = 0;
	tlog_alert(0, "%s", big);
	n = rd.next(line, sizeof(line));
	CHECK(n > Log::TEXT_MAX && n < sizeof(line) && line[n - 1] == '\n');

	/* A short buffer cuts the line, with its newline */
	tlog_info(0, "abcdef");
	n = rd.next(line, 12);
	CHECK(n == 11 && line[10] == '\n');

	/* Fall behind: a gap line, then the oldest entry left */
	for (unsigned int i = 0; i < 100; i++)
		tlog_info(0, "entry %u", i);
	n = rd.next(line, sizeof(line));
	CHECK(!strncmp(line, "[log] ", 6) && strstr(line, " entries lost\n"));
	n = rd.next(line, sizeof(line));
	CHECK(strstr(line, " entry ") != nullptr);
}

int main()
{
	test_basic();
	test_drop();
	test_threads(4096, 15);
	test_threads(64, 2);
	test_log();
	return test_result();
}
