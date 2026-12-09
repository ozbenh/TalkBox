#ifndef _TDL_FLASH_H
#define _TDL_FLASH_H

/*
 * A region of NOR flash, for storage
 *
 * Standard NOR flash behaviour: erased a sector at a time to 1's,
 * program arbitrarily by flipping bits to 0. This implementation
 * currently only programs whole pages to keep things simple.
 *
 * Note: Or a simulation of it (Linux variant).
 */

#include <cstddef>
#include <cstdint>

#include "tdl_common.h"

namespace Tdl {

	class Flash {
	public:
		virtual ~Flash() { }

		/* The region given was usable */
		virtual bool		valid() const = 0;

		/* The region's size, its erase unit, its program unit */
		virtual size_t		size() const = 0;
		virtual size_t		sector_size() const = 0;
		virtual size_t		page_size() const = 0;

		/* Read from flash, no alignment requirement. Returns amount
		 * read or a negative error
		 */
		virtual int		read(uint32_t offset, uint8_t *data,
					     size_t len) = 0;

		/* In-place reads, may not be available */
		virtual bool	        can_map() const = 0;

		/* Direct map to the flash region for reading in place (returns
		 * NULL if not available)
		 */
		virtual const uint8_t *	map() const = 0;

		/* Erase whole sectors: offset and len must be sector-aligned.
		 * Returns ERR_OK or a negative error.
		 */
		virtual int		erase(uint32_t offset, size_t len) = 0;

		/* Write whole pages: offset and len page-aligned.
		 * Returns ERR_OK or a negative error.
		 */
		virtual int		program(uint32_t offset, const uint8_t *data,
						size_t len) = 0;
	};

	/* Utility class to write to the flash in pages. It will allocate
	 * memory at construction time, so better to keep a long lived one.
	 *
	 * It assumes the flash region to be written was already erased,
	 * the purpose is strictly to chunk page write commands.
	 */
	class FlashPageWriter {
	public:
		FlashPageWriter(Flash *fl);
		~FlashPageWriter();

		bool	valid() const { return m_buf != nullptr; }

		/* Reset the writer, discard unwritten content */
		void	reset();

		/* Flush dirty data if any. Can fail */
		int	flush();

		/* Write using page commands */
		int	write(uint32_t pos, const void *data, size_t len);

	private:
		Flash *		m_flash;
		uint32_t	m_page_size;	/* page size */
		uint32_t	m_page_shift;	/* page size  in #bits */
		uint8_t *	m_buf;		/* page buffer */
		uint32_t	m_page;		/* current page index */
		bool		m_dirty;	/* contains changes */
	};
};

#endif /* _TDL_FLASH_H */
