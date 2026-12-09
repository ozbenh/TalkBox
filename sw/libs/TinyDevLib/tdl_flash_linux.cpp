/*
 * Flash standing in a file (tdl_flash_linux.h)
 */
#include <cstring>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "tdl_flash_linux.h"

Tdl::FlashLinux::FlashLinux(const char *path, size_t size, size_t sector, size_t page)
	: m_size(size), m_sector(sector), m_page(page), m_fd(-1), m_map(nullptr)
{
	struct stat st;

	if (!size || !sector || !page || size % sector || sector % page)
		return;
	m_fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	if (m_fd < 0 || fstat(m_fd, &st) != 0)
		return;
	off_t old = st.st_size;
	if ((size_t)old < size && ftruncate(m_fd, size) != 0)
		return;

	void *p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, m_fd, 0);
	if (p == MAP_FAILED)
		return;
	m_map = (uint8_t *)p;

	/* What the file didn't have yet reads erased */
	if ((size_t)old < size) {
		memset(m_map + old, 0xff, size - old);
		sync(0, size);
	}
}

Tdl::FlashLinux::~FlashLinux()
{
	if (m_map)
		munmap(m_map, m_size);
	if (m_fd >= 0)
		close(m_fd);
}

int Tdl::FlashLinux::read(uint32_t offset, uint8_t *data, size_t len)
{
	if (!m_map || !data || offset > m_size)
		return ERR_PARAM;
	size_t avail_len = m_size - offset;
	if (len > avail_len)
		len = avail_len;
	std::memcpy(data, map() + offset, len);

	return (int)len;
}

/* To the file, from the start of the page around offset */
int Tdl::FlashLinux::sync(uint32_t offset, size_t len)
{
	size_t sys_page = sysconf(_SC_PAGESIZE);
	size_t start = offset - offset % sys_page;

	return msync(m_map + start, offset + len - start, MS_SYNC) == 0 ? ERR_OK : ERR_IO;
}

int Tdl::FlashLinux::erase(uint32_t offset, size_t len)
{
	if (!m_map || offset % m_sector || len % m_sector || offset > m_size ||
	    len > m_size - offset)
		return ERR_PARAM;
	memset(m_map + offset, 0xff, len);
	return sync(offset, len);
}

int Tdl::FlashLinux::program(uint32_t offset, const uint8_t *data, size_t len)
{
	if (!m_map || !data || offset % m_page || len % m_page || offset > m_size ||
	    len > m_size - offset)
		return ERR_PARAM;
	for (size_t i = 0; i < len; i++)
		m_map[offset + i] &= data[i];
	return sync(offset, len);
}
