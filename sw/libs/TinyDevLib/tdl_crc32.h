#ifndef _TDL_CRC32_H
#define _TDL_CRC32_H

#include <cstdint>
#include <cstddef>

namespace Tdl {
	/* CRC-32 (IEEE 802.3, reflected), carried on over several pieces: start
	 * with crc 0.
	 */
	uint32_t crc32(uint32_t crc, const void *data, size_t len);
}

#endif /* _TDL_CRC32_H */
