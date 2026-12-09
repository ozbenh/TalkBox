#ifndef _TDL_FLASH_LINUX_H
#define _TDL_FLASH_LINUX_H

/*
 * Flash standing in a file (tdl_flash.h), for the simulator and other
 * Linux hosts: the file, mapped, is the region. A new file, or the part
 * of one shorter than the region, reads erased (all ones).
 *
 * It behaves as NOR flash: erase() sets whole sectors to all ones,
 * program() only clears bits (the data is ANDed in), and both check
 * their alignment. Each is synced to the file before it returns.
 */

#include "tdl_flash.h"

namespace Tdl {

	class FlashLinux : public Flash {
	public:
		/* The usual geometry, as on the RP2040's flash */
		static constexpr size_t bank_base_size()	{ return 4096; }
		static constexpr size_t default_page_size()	{ return 256; }

		/* path: the file, made if missing; size: the region's, a
		 * multiple of sector
		 */
		FlashLinux(const char *path, size_t size, size_t sector = bank_base_size(),
			   size_t page = default_page_size());
		~FlashLinux();

		virtual bool		valid() const		{ return m_map != nullptr; }
		virtual size_t		size() const		{ return m_size; }
		virtual size_t		sector_size() const	{ return m_sector; }
		virtual size_t		page_size() const	{ return m_page; }
		virtual bool	        can_map() const		{ return true; }
		virtual int		read(uint32_t offset, uint8_t *data, size_t len);
		virtual const uint8_t *	map() const		{ return m_map; }
		virtual int		erase(uint32_t offset, size_t len);
		virtual int		program(uint32_t offset, const uint8_t *data, size_t len);

	private:
		int		sync(uint32_t offset, size_t len);

		size_t		m_size;
		size_t		m_sector;
		size_t		m_page;
		int		m_fd;
		uint8_t *	m_map;
	};
};

#endif /* _TDL_FLASH_LINUX_H */
