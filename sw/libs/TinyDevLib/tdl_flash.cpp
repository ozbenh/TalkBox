#include <cstring>
#include <new>

#include "tdl_flash.h"

Tdl::FlashPageWriter::FlashPageWriter(Flash *fl)
	: m_flash(fl), m_buf(nullptr), m_page(0), m_dirty(false)
{
	m_page_size = fl->page_size();
	m_page_shift = log2_u(m_page_size);

	/* Check page size is a power of 2 */
	if (m_page_size != 1u << m_page_shift)
		return;

	m_buf = new (std::nothrow) uint8_t[m_page_size];

	reset();
}

Tdl::FlashPageWriter::~FlashPageWriter()
{
	delete [] m_buf;
}

void Tdl::FlashPageWriter::reset()
{
	m_page = 0;
	m_dirty = false;
	if (m_buf)
		memset(m_buf, 0xff, m_page_size);
}

int Tdl::FlashPageWriter::flush()
{
	int err;

	if (!valid())
		return ERR_PARAM;
	if (!m_dirty)
		return ERR_OK;
	err = m_flash->program(m_page << m_page_shift, m_buf, m_page_size);

	/* We always mark dirty false, even on error, not much else we
	 * can do anyways
	 */
	reset();
	return err;
}

int Tdl::FlashPageWriter::write(uint32_t pos, const void *data, size_t len)
{
	int err;

	if (!valid())
		return ERR_PARAM;
	while (len) {
		uint32_t page = pos >> m_page_shift;
		if (page != m_page) {
			err = flush();
			if (err != ERR_OK)
				return err;
			m_page = page;
		}
		uint32_t off = pos & ((1u << m_page_shift) - 1);
		uint32_t chunk = m_page_size - off;
		if (chunk > len)
			chunk = len;
		memcpy(m_buf + off, data, chunk);
		data = static_cast<const void *>(static_cast<const uint8_t *>(data) + chunk);
		len -= chunk;
		pos += chunk;
		m_dirty = true;
	}
	return ERR_OK;
}
