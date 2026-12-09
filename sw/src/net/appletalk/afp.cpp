/*
 * ASP and AFP, the file server's protocols (afp.h)
 */
#include <cstring>

#include "afp.h"

namespace At {

	/* Where the server info's fields start, big-endian */
	static const unsigned int INFO_VERSIONS = 2;
	static const unsigned int INFO_FLAGS = 8;
	static const unsigned int INFO_NAME = 10;

	/* Its flags that add an offset after the name, in their order */
	static const uint16_t FLAG_SIGNATURE = 0x0010;
	static const uint16_t FLAG_TCP = 0x0020;	/* the address list */

	/* An address's tag, after its length byte */
	static const uint8_t ADDR_DDP = 3;

	unsigned int Afp::remove_ip_addrs(uint8_t *p, const uint8_t *end)
	{
		long size = end - p;

		if (size < (long)INFO_NAME + 1)
			return 0;

		uint16_t flags = p[INFO_FLAGS] << 8 | p[INFO_FLAGS + 1];

		if (!(flags & FLAG_TCP))
			return 0;

		/* After the name and a pad byte to an even offset comes the signature's
		 * offset, when the flag says the server has one, and then the list's
		 */
		unsigned int at = INFO_NAME + 1 + p[INFO_NAME];

		at = (at + 1) & ~1u;
		if (flags & FLAG_SIGNATURE)
			at += 2;
		if (at + 2 > (unsigned long)size)
			return 0;

		unsigned int list = p[at] << 8 | p[at + 1];

		if (list >= (unsigned long)size)
			return 0;

		/* Check the whole list before changing it */
		uint8_t *first = p + list + 1;
		unsigned int count = p[list];
		uint8_t *a = first;

		for (unsigned int i = 0; i < count; i++) {
			if (end - a < 2 || a[0] < 2 || end - a < a[0])
				return 0;
			a += a[0];
		}

		uint8_t *out = first;
		unsigned int kept = 0;

		a = first;
		for (unsigned int i = 0; i < count; i++) {
			unsigned int len = a[0];

			if (a[1] == ADDR_DDP) {
				memmove(out, a, len);
				out += len;
				kept++;
			}
			a += len;
		}
		p[list] = kept;
		return count - kept;
	}

	/* The names of the versions up to AFP 2.1, the ones trim_versions() keeps */
	static const char *const VERSIONS_21[] = {
		"AFPVersion 1.1", "AFPVersion 2.0", "AFPVersion 2.1",
	};

	/* Return whether the Pascal string v names a version up to AFP 2.1 */
	static bool version_21(const uint8_t *v)
	{
		for (const char *name : VERSIONS_21) {
			if (v[0] == strlen(name) && !memcmp(v + 1, name, v[0]))
				return true;
		}
		return false;
	}

	unsigned int Afp::trim_versions(uint8_t *p, const uint8_t *end)
	{
		long size = end - p;

		if (size < (long)INFO_VERSIONS + 2)
			return 0;

		unsigned int list = p[INFO_VERSIONS] << 8 | p[INFO_VERSIONS + 1];

		if (list >= (unsigned long)size)
			return 0;

		/* Each version is a Pascal string. Check them all before changing any. */
		unsigned int count = p[list];
		uint8_t *first = p + list + 1;
		uint8_t *v = first;

		for (unsigned int i = 0; i < count; i++) {
			if (end - v < 1 || end - v < 1 + v[0])
				return 0;
			v += 1 + v[0];
		}

		uint8_t *out = first;
		unsigned int kept = 0;

		v = first;
		for (unsigned int i = 0; i < count; i++) {
			unsigned int len = 1 + v[0];

			if (version_21(v)) {
				memmove(out, v, len);
				out += len;
				kept++;
			}
			v += len;
		}
		p[list] = kept;
		return count - kept;
	}

} /* namespace At */
