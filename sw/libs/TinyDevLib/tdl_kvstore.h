#ifndef _TDL_KVSTORE_H
#define _TDL_KVSTORE_H

/*
 * A log-based key-value store in a region of flash (tdl_flash.h), safe
 * against a power failure.
 *
 * Note: It's layed on top of tdl_flash.h but currently requires the
 * ability to map(). This will need fixing if we ever want to use it
 * with things like i2c EEPROMs or non-mapped SPI flash chips.
 *
 * Keys are 32 bits, often four characters, as Mac OS's types (kv_key()).
 * Values are bytes. A zero-length key is a removed key
 *
 * The flash region is split in two banks, A and B. A bank size is a
 * multiple of the underlying flash sector size.
 *
 * Writing uses a log structure: each set() or del() appends a
 * log record, and the last record for a key is canonical. When the log
 * is full, the banks are swapped:
 *
 * 1. The other bank is erased
 * 2. Its header is written  with the next sequence number and the
 *    geometry, but its signature is left blank
 * 3. For each key still having a value, a copy of the latest record
 *    of that key is added
 * 4. Finally, the signature is written in the header, making the
 *    new bank the new active one.
 *
 * At start-up, we pick the bank with a valid header and the newest
 * sequence number.
 *
 * Possible improvements:
 *  - Limit key lens to 16-bit, use the saved bits as back-pointer
 *    so find() can work backwards and thus stop on first hit
 *  - Deal with non-directly mapped flashes. The rework since version 1
 *    actually made it harder. That said it's unlikely to be a real
 *    issue and if we deal with tiny EEPROMs we can always just cache
 *    then
 *  - Deal with ECC flash that won't let you rewrite a page. That's
 *    trickier, we rely on appending at header boundary. We would have
 *    to play games here to allow appends to "jump" to the next
 *    write page (and thus not stop on the first emtpy header). Or we
 *    could make the headers page sized on these things, but that would
 *    probably mean rewriting to not use arrays the way I currently do
 *    (which would then also help with the previous item).
 *  - Add an (optional) key index (closed hashing hash, sized to be at
 *    least the number of record headers in the bank, so it cannot be
 *    full). Allocated in the constructor, speeds up lookups and
 *    compactions. Populated at scan() and set().
 */

#include <cstddef>
#include <cstdint>

#include "tdl_common.h"
#include "tdl_flash.h"

namespace Tdl {

	/* Compilers don't like Apple old 'abcd' extension for representing
	 * 32-bit numbers using characters, so here's a little helper to do
	 * it from a string at compile time
	 */
	constexpr uint32_t kv_key(const char (&s)[5])
	{
		return (uint32_t)(uint8_t)s[0] << 24 | (uint32_t)(uint8_t)s[1] << 16 |
		       (uint32_t)(uint8_t)s[2] << 8 | (uint32_t)(uint8_t)s[3];
	}

	class KVStore {
	public:
		/* Pass the Tdl::Flash object representing the region */
		KVStore(Flash *flash);
		~KVStore();

		/* Check if everything initialized properly */
		inline bool	valid() const		{ return m_pwriter && m_pwriter->valid(); }

		/* Read key into buf, max bytes at most. Returns the key full
		 * length (which may be more than max), ERR_NOT_FOUND if the key
		 * doesn't exist or an underlying flash error.
		 */
		int		get(uint32_t key, void *buf, size_t max) const;

		/* Write a key. Returns ERR_OK, ERR_MEMORY if it doesn't fit, or an
		 * error from the flash.
		 * Note: Nothing is written if key's value doesn't change. 
		 */
		int		set(uint32_t key, const void *data, size_t len);

		/* Delete a key. Returns ERR_OK, ERR_NOT_FOUND if the key is already
		 * gone
		 */
		int		del(uint32_t key);

	private:
		/* The bank is a series of headers mixed with data. The bank header
		 * followed by a record header and it's data etc... the headers are
		 * always 16 bytes and aligned to 16 bytes, so the bank can be
		 * effectively treated as an array of headers. The first 4 bytes of
		 * data are in the header (avoids using 32-bytes for a short key)
		 */
		static const uint32_t HEADER_SIZE = 16;
		static const uint32_t HEADER_SHIFT = 4;
		static_assert(HEADER_SIZE == 1u << HEADER_SHIFT);

		struct BankHeader {
			uint32_t	sig;	/* Signature */
			uint32_t	seq;	/* Sequence */
			uint32_t	size;	/* Bank size */
			uint32_t	pad;
		};
		static_assert(sizeof(BankHeader) == HEADER_SIZE);

		static const uint32_t BANK_SIGNATURE = kv_key("TKV2");
		
		struct RecordHeader {
			uint32_t	key;	/* The key, or 0xffffffff if record unused */
			uint32_t	len;	/* Data length or 0 for a removed key */
			uint32_t	crc;	/* CRC includes the header without the CRC field */
			uint8_t		data[4];
		};
		static_assert(sizeof(RecordHeader) == HEADER_SIZE);
		static const uint32_t DATA_OFFSET = offsetof(RecordHeader, data);
		static const uint32_t ERASED = 0xffffffffu;	/* in the key */

		enum RecType { REC_OK, REC_FREE, REC_BAD };
		
		struct Bank {
			BankHeader	h;
			RecordHeader	r[];
		};


		const Bank *		bank(unsigned int b) const;
		unsigned int		bank_of(const RecordHeader *r) const;
		const RecordHeader *	bank_end(unsigned int bank_no) const;
		bool			check_bank(unsigned int b, uint32_t *seq) const;
		RecType			check_record(const RecordHeader *r, const RecordHeader **next) const;
		const RecordHeader *	next_record(const RecordHeader *r, uint32_t len) const;
		uint32_t		record_crc(uint32_t key, uint32_t len, const void *data) const;
		bool			key_fits(unsigned int bank_no, const RecordHeader *tail,
						 uint32_t len) const;
		bool			scan(unsigned int bank_no, const RecordHeader **tail);
		const RecordHeader *	find(uint32_t key) const;
		int			write_record(unsigned int bank_no, const RecordHeader *r,
						     uint32_t key, uint32_t len, const void *data);
		bool			superseded(const RecordHeader *r) const;
		int			append(uint32_t key, uint32_t len, const void *data);
		int			compact(const RecordHeader *prev_r, uint32_t key, uint32_t len,
						const void *data);
	
		Flash *			m_flash;
		FlashPageWriter *	m_pwriter;
		uint32_t		m_bank_size;	/* Bank size in bytes */
		int			m_active;	/* the current bank in use or -1 */
		uint32_t		m_seq;		/* its sequence number */
		const RecordHeader *	m_tail;		/* where its log ends */
		bool			m_bad_tail;	/* compact first, leftovers at the end */
	};
};

#endif /* _TDL_KVSTORE_H */
