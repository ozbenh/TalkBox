#ifndef _TDL_FLASH_RP2040_H
#define _TDL_FLASH_RP2040_H

/*
 * Pi Pico's flash
 *
 * This uses the SDK under the hood for erasing and programming
 * via flash_safe_execute(). As a result nothing may run from flash
 * while erasing or programming. So interrupts are off on this core,
 * for about a millisecond a page write and tens of milliseconds a
 * sector erase.
 * The other core must be safe too: either paused via
 * flash_safe_execute_core_init(), or never touching flash using
 * PICO_FLASH_ASSUME_COREn_SAFE and 100% memory based core.
 *
 * What is programmed must not itself be in flash.
 */

#include "hardware/flash.h"

#include "tdl_flash.h"

namespace Tdl {

	class FlashRP2040 : public Flash {
	public:
		/* The region's size must be a multiple of this */
		static constexpr size_t bank_base_size()	{ return FLASH_SECTOR_SIZE; }

		/* offset: from the start of flash. offset and size must be
		 * sector-aligned, and inside the flash
		 */
		FlashRP2040(uint32_t offset, size_t size);

		virtual bool		valid() const		{ return m_valid; }
		virtual size_t		size() const		{ return m_size; }
		virtual size_t		sector_size() const	{ return FLASH_SECTOR_SIZE; }
		virtual size_t		page_size() const	{ return FLASH_PAGE_SIZE; }
		virtual int		read(uint32_t offset, uint8_t *data, size_t len);
		virtual bool	        can_map() const		{ return true; }
		virtual const uint8_t *	map() const;
		virtual int		erase(uint32_t offset, size_t len);
		virtual int		program(uint32_t offset, const uint8_t *data, size_t len);

	private:
		uint32_t	m_offset;
		size_t		m_size;
		bool		m_valid;
	};
};

#endif /* _TDL_FLASH_RP2040_H */
