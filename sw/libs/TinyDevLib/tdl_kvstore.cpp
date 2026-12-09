/*
 * A key-value store in flash (tdl_kvstore.h)
 */
#include <cstring>

#include "tdl_kvstore.h"
#include "tdl_crc32.h"

uint32_t Tdl::KVStore::record_crc(uint32_t key, uint32_t len, const void *data) const
{
	uint32_t crc = Tdl::crc32(0, &key, 4);

	crc = Tdl::crc32(crc, &len, 4);
	return Tdl::crc32(crc, data, len);
}

Tdl::KVStore::KVStore(Flash *flash)
	: m_flash(flash), m_pwriter(nullptr), m_bank_size(0), m_active(-1),
	  m_seq(0), m_tail(nullptr), m_bad_tail(false)
{
	if (!flash || !flash->valid() || !flash->can_map())
		return;

	size_t sector = flash->sector_size(), page = flash->page_size();
	size_t size = flash->size();

	/* Check operational parameters */
	if (!sector || !page || sector % page || size % (2 * sector) || !size ||
	    sector % HEADER_SIZE)
		return;

	/* A bank must have at least room for one bank header and one record header */
	m_bank_size = size / 2;
	if (m_bank_size <  2 * HEADER_SIZE)
		return;

	/* Find out which bank is latest. The newest bank is the one whose sequence
	 * number is the highest, but we handle wraparound (not that it should ever
	 * matter, the flash would wrap before that).
	 */
	uint32_t seq0 = 0, seq1 = 0, seqdiff;
	bool v0 = check_bank(0, &seq0), v1 = check_bank(1, &seq1);

	seqdiff = seq0 - seq1;
	if (v0 && (!v1 || seqdiff < 0x80000000u))  {
		m_active = 0;
		m_seq = seq0;
	} else if (v1) {
		m_active = 1;
		m_seq = seq1;
	}

	/* If we have a valid bank scan it  */
	if (m_active >= 0)
		m_bad_tail = scan(m_active, &m_tail);

	/* Create a page writer */
	m_pwriter = new (std::nothrow) FlashPageWriter(flash);
}

Tdl::KVStore::~KVStore()
{
	delete m_pwriter;
}

const Tdl::KVStore::Bank *Tdl::KVStore::bank(unsigned int b) const
{
	return (const Bank *)(m_flash->map() + b * m_bank_size);
}

unsigned int Tdl::KVStore::bank_of(const RecordHeader *r) const
{
	return (const uint8_t *)r < (const uint8_t *)bank(1) ? 0 : 1;
}

const Tdl::KVStore::RecordHeader * Tdl::KVStore::bank_end(unsigned int bank_no) const
{
	return bank(bank_no)->r + (m_bank_size >> HEADER_SHIFT) - 1;
}

bool Tdl::KVStore::check_bank(unsigned int b, uint32_t *seq) const
{
	const BankHeader *h = &bank(b)->h;

	if (h->sig != BANK_SIGNATURE || h->size != m_bank_size)
		return false;
	*seq = h->seq;
	return true;
}

const Tdl::KVStore::RecordHeader * Tdl::KVStore::next_record(const RecordHeader *r, uint32_t len) const
{
	/* Make a partial chunk hit the next boundary */
	uint32_t topup_len = DATA_OFFSET + len + HEADER_SIZE - 1;
	return r + (topup_len >> HEADER_SHIFT);
}

/* Check a record validity, return if it's free, bad or valid, and
 * optionally provide the next record
 */
Tdl::KVStore::RecType Tdl::KVStore::check_record(const RecordHeader *r, const RecordHeader **next) const
{
	const RecordHeader *n;

	/* Basic sanity checks */
	if (r->key == ERASED && r->len == ERASED) {
		if (r->crc != ERASED)
			return REC_BAD;
		return REC_FREE;
	}
	/* Ensure next_record() doesn't wrap */
	if (r->len > m_bank_size)
		return REC_BAD;

	/* Ensure the record doesn't overflow the bank */
	n = next_record(r, r->len);
	if (n > bank_end(bank_of(r)))
		return REC_BAD;

	/* Check CRC */
	if (r->crc != record_crc(r->key, r->len, r->data))
		return REC_BAD;

	if (next)
		*next = n;
	return REC_OK;
}

/* Scan the log, calculate the tail, returns if there's a bad tail */
bool Tdl::KVStore::scan(unsigned int bank_no, const RecordHeader **tail)
{
	const RecordHeader *r = bank(bank_no)->r;
	const RecordHeader *end = bank_end(bank_no);

	for (*tail = r;  *tail < end; *tail = r) {
		RecType rd = check_record(r, &r);
		if (rd == REC_OK)
			continue;
		if (rd == REC_BAD)
			return true;
		break;
	}

	/* Check that free space after the last record is properly
	 * erased: An interrupted write may have left bits after
	 * what looks like an "erased" header.
	 */
	const uint8_t *p = r->data;
	const uint8_t *end_p = reinterpret_cast<const uint8_t *>(end);
	while (p < end_p) {
		if (*(p++) != 0xff)
			return true;
	}
	return false;
}

/* key's latest record in the log in use */
const Tdl::KVStore::RecordHeader * Tdl::KVStore::find(uint32_t key) const
{
	const RecordHeader *r, *next, *found = nullptr;

	if (!valid() || m_active < 0)
		return nullptr;
	
	for (r = bank(m_active)->r; r < m_tail; r = next) {
		if (check_record(r, &next) != REC_OK)
			break;
		if (r->key == key)
			found = r;
	}
	if (found && found->len == 0)
		return nullptr;
	return found;
}

int Tdl::KVStore::get(uint32_t key, void *buf, size_t max) const
{
	const RecordHeader *r;

	if (!valid())
		return ERR_PARAM;
	r = find(key);
	if (!r)
		return ERR_NOT_FOUND;
	memcpy(buf, r->data, r->len < max ? r->len : max);
	return (int)r->len;
}

int Tdl::KVStore::write_record(unsigned int bank_no, const RecordHeader *r,
			       uint32_t key, uint32_t len, const void *data)
{
	/* Calculate write position */
	uint32_t base = bank_no * m_bank_size;
	uint32_t pos;
	int err;

	pos = base + ((r - bank(bank_no)->r + 1) << HEADER_SHIFT);

	/* It doesn't matter much whether we write the data or the header
	 * first since the CRC will (hopefully) ensure consistency, and
	 * there is no telling in what order the FlashPageWriter writes
	 * things without an explicit flush, so let's not bother and just
	 * write the header first
	 */
	RecordHeader new_r = {
		.key = key,
		.len = len,
		.crc = record_crc(key, len, data),
		.data = 0
	};
	err = m_pwriter->write(pos, &new_r, DATA_OFFSET);
	if (err != ERR_OK)
		return err;

	/* Then the data */
	return m_pwriter->write(pos + DATA_OFFSET, data, len);
}

/* A record at the end of the log in use, checked once written */
int Tdl::KVStore::append(uint32_t key, uint32_t len, const void *data)
{
	const RecordHeader *r;
	int err;

	/* Caller already checked there is room */
	r = m_tail;
	err = write_record(m_active, r, key, len, data);
	if (err == ERR_OK)
		err = m_pwriter->flush();
	else
		m_pwriter->reset();

	/* Check the record and update the tail. Should we also memcmp ? */
	if (err != ERR_OK || check_record(r, &m_tail) != REC_OK) {
		m_bad_tail = true;
		return err != ERR_OK ? err : ERR_IO;
	}
	return ERR_OK;
}

/* A later record has r's key. Used by compaction, which turns into O^2
 * but will do for now
 */
bool Tdl::KVStore::superseded(const RecordHeader *r) const
{
	uint32_t key = r->key;

	while ((r = next_record(r, r->len)) < m_tail) {
		if (check_record(r, NULL) != REC_OK)
			break;
		if (r->key == key)
			return true;
	}
	return false;
}

/* Compaction:
 *
 * Erase new bank, copy each valid key "latest" version into it, taking
 * into account the new key being written (or deleted)
 */
int Tdl::KVStore::compact(const RecordHeader *prev_r, uint32_t key, uint32_t len,
			  const void *data)
{       
	unsigned int other_bank = m_active < 0 ? 0 : 1 - m_active;
	uint32_t base = other_bank * m_bank_size;
	const RecordHeader *new_tail = bank(other_bank)->r;
	int new_key_err = ERR_OK;

	/* We could check if it will fit by calculating the size after
	 * compaction before doing it, but that's yet another O^2 walk
	 * for a corner case, so let's not. Easier done if/when we add
	 * an index...
	 */

	/* First erase the other guy */
	int err = m_flash->erase(base, m_bank_size);
	if (err != ERR_OK)
		return err;

	/* Write the header without its signature (we do that last) */
	BankHeader h = {
		.sig = ERASED,
		.seq = m_seq + 1,
		.size = m_bank_size,
		.pad = ERASED, /* Keep the pad erased in case we want
				* to use it later and for the compare below
			        */
	};
	err = m_pwriter->write(base, &h, HEADER_SIZE);
	if (err != ERR_OK)
		goto fail;
	
	/* Now walk the records and copy them over */
	if (m_active >= 0) {
		const RecordHeader *r, *next, *dest;
		dest = bank(other_bank)->r;
		for (r = bank(m_active)->r; r < m_tail; r = next) {
			if (check_record(r, &next) != REC_OK)
				break;
			/* Skip the key we are going to update, a deleted key record
			 * or any superseeded key. Sadly O^2, see improvements list
			 * in the .h
			 */
			if (r->key == key || r->len == 0 || superseded(r))
				continue;
			err = write_record(other_bank, dest, r->key, r->len, r->data);
			if (err != ERR_OK)
				goto fail;
			dest = next_record(dest, r->len);
		}
		new_tail = dest;
	}

	/* Now let's try to write the new key if any */
	if (len > 0) {
		/* Note: We swallow most errors here as there isn't much we can
		 * do about them at this point and the subsquent scan() will verify
		 * the integrity of the bank
		 */

		/* Does it fit ? */
		if (key_fits(other_bank, new_tail, len)) {
			write_record(other_bank, new_tail, key, len, data);
			new_tail = next_record(new_tail, len);
		} else {
			/* It doesn't ... set error to ERR_MEMORY and try to put back
			 * the previous value for the key (if any)
			 */
			new_key_err = ERR_MEMORY;
			if (prev_r) {
				write_record(other_bank, new_tail, prev_r->key,
					     prev_r->len, prev_r->data);
				new_tail = next_record(new_tail, prev_r->len);
			}
		}
	}

	/* Flush everything we wrote, the signature hasn't been written yet */
	err = m_pwriter->flush();
	if (err != ERR_OK)
		goto fail;

	/* Verify the header made it */
	if (memcmp(&h, &bank(other_bank)->h, sizeof(h)) != 0) {
		err = ERR_IO;
		goto fail;
	}		

	/* Then scan the new bank to make sure everything is in order */
	const RecordHeader *new_tail_2;
	/* Something went wrong .. abort */
	if (scan(other_bank, &new_tail_2) || new_tail != new_tail_2)
		return ERR_IO;

	/* Write the signature, the new bank is live, update various globals */
	h.sig = BANK_SIGNATURE;
	/* Ignore errors here, because we will read back anyways */
	m_pwriter->write(base, &h.sig, 4);
	m_pwriter->flush();
	/* It didn't stick, abort */
	if (bank(other_bank)->h.sig != BANK_SIGNATURE) {
		err = ERR_IO;
		goto fail;
	}
	m_bad_tail = false;
	m_active = other_bank;
	m_seq = h.seq;
	m_tail = new_tail;
	return new_key_err;
fail:
	m_pwriter->reset();
	return err;
}

bool Tdl::KVStore::key_fits(unsigned int bank_no, const RecordHeader *tail,
			    uint32_t len) const
{
	return tail &&
		DATA_OFFSET + len <= (uint32_t)((bank_end(bank_no) - tail) << HEADER_SHIFT);
}

int Tdl::KVStore::set(uint32_t key, const void *data, size_t len)
{
	const RecordHeader *r;

	if (!valid())
		return ERR_PARAM;
	if (key == ERASED || (len && !data) ||
	    (HEADER_SIZE + DATA_OFFSET + len) > m_bank_size)
		return ERR_PARAM;

	/* Already so: nothing to write */
	r = find(key);
	if (!len && !r)
		return ERR_NOT_FOUND;
	if (r && r->len == len && !memcmp(r->data, data, len))
		return ERR_OK;

	/* Try to append. A bad tail prevents any write without compaction */
	if (!m_bad_tail && key_fits(m_active, m_tail, len))
		return append(key, (uint32_t)len, data);

	/* Doesn't fit. Swap bank & compact */
	return compact(r, key, (uint32_t)len, data);
}

int Tdl::KVStore::del(uint32_t key)
{
	return set(key, nullptr, 0);
}
