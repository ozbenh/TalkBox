/*
 * Byte order (tdl_endian.h): the swaps and conversions, and the fixed-order field types:
 * the bytes they store, the values they read back, their size and alignment, fields at
 * odd offsets, and constants made at compile time.
 */
#include <cstdio>
#include <cstring>

#include "tdl_endian.h"

#include "check.h"

using namespace Tdl;

/* A header with fields at odd offsets, as in a packet after a 3-byte header */
struct Header {
	uint8_t		kind;
	be16		len;
	be32		id;
	le16		port;
	le32		count;
	be64		stamp;
	le64		serial;
};
static_assert(sizeof(Header) == 1 + 2 + 4 + 2 + 4 + 8 + 8, "no padding");
static_assert(alignof(be16) == 1 && alignof(be32) == 1 && alignof(be64) == 1, "byte aligned");
static_assert(alignof(le16) == 1 && alignof(le32) == 1 && alignof(le64) == 1, "byte aligned");

/* Made at compile time, and compared there */
static constexpr be16 ETHERTYPE_DDP = 0x809b;
static_assert(ETHERTYPE_DDP == 0x809b, "constexpr read");
static_assert(swap16(0x1234) == 0x3412 && swap32(0x12345678) == 0x78563412, "constexpr swap");
static_assert(swap64(0x0102030405060708ull) == 0x0807060504030201ull, "constexpr swap64");

static void test_helpers()
{
	uint16_t v16 = 0x1234;
	uint32_t v32 = 0x12345678;
	uint64_t v64 = 0x0102030405060708ull;
	uint8_t b[8];

	memcpy(b, &v16, 2);
	CHECK(cpu_endian == (b[0] == 0x34 ? little_endian : big_endian));
	CHECK(be16_to_cpu(cpu_to_be16(v16)) == v16 && le16_to_cpu(cpu_to_le16(v16)) == v16);
	CHECK(be32_to_cpu(cpu_to_be32(v32)) == v32 && le32_to_cpu(cpu_to_le32(v32)) == v32);
	CHECK(be64_to_cpu(cpu_to_be64(v64)) == v64 && le64_to_cpu(cpu_to_le64(v64)) == v64);

	v64 = cpu_to_be64(v64);
	memcpy(b, &v64, 8);
	CHECK(b[0] == 0x01 && b[7] == 0x08);
	printf("  helpers: swaps and conversions, %s-endian CPU\n",
	       cpu_endian == little_endian ? "little" : "big");
}

/* Write each field into a buffer at an odd offset, and check the bytes and the values */
static void test_fields()
{
	uint8_t buf[1 + sizeof(Header)];
	Header *h = (Header *)(buf + 1);
	static const uint8_t want[] = {
		0x07,
		0x01, 0x02,
		0x0a, 0x0b, 0x0c, 0x0d,
		0x92, 0x07,
		0x04, 0x03, 0x02, 0x01,
		0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18,
		0x28, 0x27, 0x26, 0x25, 0x24, 0x23, 0x22, 0x21,
	};

	memset(buf, 0, sizeof(buf));
	h->kind = 7;
	h->len = 0x0102;
	h->id = 0x0a0b0c0d;
	h->port = 1938;
	h->count = 0x01020304;
	h->stamp = 0x1112131415161718ull;
	h->serial = 0x2122232425262728ull;
	CHECK(!memcmp(buf + 1, want, sizeof(want)));

	CHECK(h->len == 0x0102 && h->id == 0x0a0b0c0d && h->port == 1938);
	CHECK(h->count == 0x01020304u && h->stamp == 0x1112131415161718ull);
	CHECK(h->serial == 0x2122232425262728ull);

	/* Reads, compares and copies between fields go through the values */
	uint16_t len = h->len;
	CHECK(len == 0x0102 && h->len == ETHERTYPE_DDP - 0x7f99);
	be16 copy = h->len;
	CHECK(copy == h->len);
	h->len = h->len + 1;
	CHECK(h->len == 0x0103 && buf[3] == 0x03);
	printf("  fields: bytes on the wire and values back, at odd offsets\n");
}

int main()
{
	printf("test_endian\n");
	test_helpers();
	test_fields();
	return test_result();
}
