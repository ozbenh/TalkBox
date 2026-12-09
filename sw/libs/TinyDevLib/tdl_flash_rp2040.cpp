/*
 * A region of the RP2040's or RP2350's own flash (tdl_flash_rp2040.h)
 */
#include "pico/flash.h"
#include "hardware/regs/addressmap.h"

#include "tdl_flash_rp2040.h"

#include <cstring>

namespace {
	struct FlashOp {
		uint32_t	offset;		/* from the start of flash */
		const uint8_t *	data;		/* nullptr: erase */
		size_t		len;
	};

	void do_flash_op(void *param)
	{
		const FlashOp *op = (const FlashOp *)param;

		if (op->data)
			flash_range_program(op->offset, op->data, op->len);
		else
			flash_range_erase(op->offset, op->len);
	}

	inline int run(const FlashOp *op)
	{
		return flash_safe_execute(do_flash_op, (void *)op, UINT32_MAX) == PICO_OK ?
		       Tdl::ERR_OK : Tdl::ERR_IO;
	}
}

Tdl::FlashRP2040::FlashRP2040(uint32_t offset, size_t size)
	: m_offset(offset), m_size(size)
{
	m_valid = size && !(offset % FLASH_SECTOR_SIZE) && !(size % FLASH_SECTOR_SIZE) &&
		  offset < PICO_FLASH_SIZE_BYTES && size <= PICO_FLASH_SIZE_BYTES - offset;
}

int Tdl::FlashRP2040::read(uint32_t offset, uint8_t *data, size_t len)
{
	if (!m_valid || !data || offset > m_size)
		return ERR_PARAM;
	size_t avail_len = m_size - offset;
	if (len > avail_len)
		len = avail_len;
	std::memcpy(data, map() + offset, len);

	return (int)len;
}

const uint8_t *Tdl::FlashRP2040::map() const
{
	return (const uint8_t *)(XIP_BASE + m_offset);
}

int Tdl::FlashRP2040::erase(uint32_t offset, size_t len)
{
	if (!m_valid || offset % FLASH_SECTOR_SIZE || len % FLASH_SECTOR_SIZE ||
	    offset >= m_size || len > m_size - offset)
		return ERR_PARAM;

	FlashOp op = { m_offset + offset, nullptr, len };
	return run(&op);
}

int Tdl::FlashRP2040::program(uint32_t offset, const uint8_t *data, size_t len)
{
	if (!m_valid || !data || offset % FLASH_PAGE_SIZE || len % FLASH_PAGE_SIZE ||
	    offset >= m_size || len > m_size - offset)
		return ERR_PARAM;

	FlashOp op = { m_offset + offset, data, len };
	return run(&op);
}
