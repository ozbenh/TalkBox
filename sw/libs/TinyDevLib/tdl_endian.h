#ifndef _TDL_ENDIAN_H
#define _TDL_ENDIAN_H

/*
 * Byte order: swaps and conversions between the CPU's order and a fixed one, and types
 * for fields stored in a fixed order, as in packets on the wire or data on a disk.
 *
 * A field of type be16, be32, le16 or le32 (be64 and le64 where uint64_t exists) holds
 * its value in that byte order, and converts on every read and every write, so code that
 * uses it can't forget a swap:
 *
 *	struct DdpLong {
 *		Tdl::be16	len;
 *		Tdl::be16	cksum;
 *		Tdl::be16	dnet, snet;
 *		uint8_t		dnode, snode, dsock, ssock, type;
 *	};
 *
 *	DdpLong *h = (DdpLong *)skb->data();
 *	if (h->dnet == net)		// reads the value in the CPU's order
 *		...
 *	h->snet = other;		// stores it big-endian
 *
 * These types have an alignment of 1, so a struct made of them and of bytes has no
 * padding, and can sit at any offset in a buffer: the compiler reads an unaligned field
 * as such. Their default constructor does nothing, so a struct made of them can overlay
 * a buffer. Everything here is inline and constexpr, and a swap compiles to the
 * CPU's byte reverse instruction where it has one.
 */

#include <cstdint>

namespace Tdl {

	typedef enum {
		big_endian,
		little_endian,
	} endian_t;
	const endian_t cpu_endian =
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
		little_endian;
#else
		big_endian;
#endif

	constexpr uint16_t swap16(uint16_t data) { return __builtin_bswap16(data); }
	constexpr uint32_t swap32(uint32_t data) { return __builtin_bswap32(data); }
#ifdef UINT64_MAX
	constexpr uint64_t swap64(uint64_t data) { return __builtin_bswap64(data); }
#endif

#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	constexpr uint16_t le16_to_cpu(uint16_t data) { return data; }
	constexpr uint16_t cpu_to_le16(uint16_t data) { return data; }
	constexpr uint32_t le32_to_cpu(uint32_t data) { return data; }
	constexpr uint32_t cpu_to_le32(uint32_t data) { return data; }

	constexpr uint16_t be16_to_cpu(uint16_t data) { return swap16(data); }
	constexpr uint16_t cpu_to_be16(uint16_t data) { return swap16(data); }
	constexpr uint32_t be32_to_cpu(uint32_t data) { return swap32(data); }
	constexpr uint32_t cpu_to_be32(uint32_t data) { return swap32(data); }
#ifdef UINT64_MAX
	constexpr uint64_t le64_to_cpu(uint64_t data) { return data; }
	constexpr uint64_t cpu_to_le64(uint64_t data) { return data; }
	constexpr uint64_t be64_to_cpu(uint64_t data) { return swap64(data); }
	constexpr uint64_t cpu_to_be64(uint64_t data) { return swap64(data); }
#endif
#else
	constexpr uint16_t le16_to_cpu(uint16_t data) { return swap16(data); }
	constexpr uint16_t cpu_to_le16(uint16_t data) { return swap16(data); }
	constexpr uint32_t le32_to_cpu(uint32_t data) { return swap32(data); }
	constexpr uint32_t cpu_to_le32(uint32_t data) { return swap32(data); }

	constexpr uint16_t be16_to_cpu(uint16_t data) { return data; }
	constexpr uint16_t cpu_to_be16(uint16_t data) { return data; }
	constexpr uint32_t be32_to_cpu(uint32_t data) { return data; }
	constexpr uint32_t cpu_to_be32(uint32_t data) { return data; }
#ifdef UINT64_MAX
	constexpr uint64_t le64_to_cpu(uint64_t data) { return swap64(data); }
	constexpr uint64_t cpu_to_le64(uint64_t data) { return swap64(data); }
	constexpr uint64_t be64_to_cpu(uint64_t data) { return data; }
	constexpr uint64_t cpu_to_be64(uint64_t data) { return data; }
#endif
#endif

	/* A T stored in big-endian order if BIG, little-endian otherwise. Use the names
	 * below.
	 */
	template <typename T, bool BIG>
	class __attribute__((packed)) Endian {
		static_assert(sizeof(T) == 2 || sizeof(T) == 4 || sizeof(T) == 8,
			      "Endian holds 16, 32 or 64 bits");

	public:
		Endian() = default;
		constexpr Endian(T v) : m_v(order(v))		{ }
		constexpr operator T() const			{ return order(m_v); }

	private:
		/* Swap v, unless the CPU uses this order already. The same swap goes
		 * both ways.
		 */
		static constexpr T order(T v)
		{
			if (BIG == (cpu_endian == big_endian))
				return v;
			if constexpr (sizeof(T) == 2)
				return swap16(v);
			else if constexpr (sizeof(T) == 4)
				return swap32(v);
#ifdef UINT64_MAX
			else
				return swap64(v);
#endif
		}

		T	m_v;
	};

	using be16 = Endian<uint16_t, true>;
	using be32 = Endian<uint32_t, true>;
	using le16 = Endian<uint16_t, false>;
	using le32 = Endian<uint32_t, false>;
#ifdef UINT64_MAX
	using be64 = Endian<uint64_t, true>;
	using le64 = Endian<uint64_t, false>;
#endif

} /* namespace Tdl */

#endif /* _TDL_ENDIAN_H */
