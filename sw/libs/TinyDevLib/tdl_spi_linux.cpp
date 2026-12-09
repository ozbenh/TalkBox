#include <fcntl.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>
#include <unistd.h>

#include <cstring>

#include "tdl_spi_linux.h"

using namespace Tdl;

Tdl::SPIDevLinux::SPIDevLinux(const char * port_path)
	: m_port(-1), m_port_path(port_path), m_selected(0)
{ }

int Tdl::SPIDevLinux::configure(unsigned int freq, bit_order_t bit_order,
				mode_t mode)
{
	if (m_port >= 0)
		close(m_port);
	m_port = open(m_port_path, O_RDWR);
	if (m_port < 0)
		return ERR_UNSUPPORTED;

	m_freq = freq;
	m_bits = 8;

	uint8_t k_mode, k_bits = m_bits;
	uint32_t k_speed = m_freq;

	switch(mode) {
	case mode_3: k_mode = SPI_MODE_3; break;
	case mode_2: k_mode = SPI_MODE_2; break;
	case mode_1: k_mode = SPI_MODE_1; break;
	default:
	case mode_0: k_mode = SPI_MODE_0; break;
	}
	if (bit_order == lsb_first)
		k_mode |= SPI_LSB_FIRST;

	if (ioctl(m_port, SPI_IOC_WR_MODE, &k_mode) < 0 ||
	    ioctl(m_port, SPI_IOC_WR_BITS_PER_WORD, &k_bits) < 0 ||
	    ioctl(m_port, SPI_IOC_WR_MAX_SPEED_HZ, &k_speed) < 0) {
		close(m_port);
		m_port = -1;
		return ERR_UNSUPPORTED;
	}

	return 0;
}

Tdl::SPIDevLinux::~SPIDevLinux()
{
	if (m_port >= 0)
		close(m_port);
}


int Tdl::SPIDevLinux::write(const uint8_t *data, size_t len)
{
	return transfer(data, NULL, len);
}

int Tdl::SPIDevLinux::read(uint8_t *out_data, size_t len, uint8_t send_val)
{
	if (len == 0)
		return 0;

	/* The kernel sends zeroes when there is no TX buffer */
	uint8_t tx[len];
	memset(tx, send_val, len);
	return transfer(tx, out_data, len);
}

int Tdl::SPIDevLinux::cmd(const uint8_t *cmd, size_t cmd_len,
			  const uint8_t *data, size_t data_len)
{
	int rc0, rc1 = 0;

	select();
	rc0 = transfer(cmd, NULL, cmd_len);
	if (rc0 >= 0)
		rc1 = transfer(data, NULL, data_len);
	deselect();
	if (rc0 < 0 || rc1 < 0)
		return ERR_IO;
	return rc0 + rc1;
}

int Tdl::SPIDevLinux::transfer(const uint8_t *out_data, uint8_t *in_data, size_t len)
{
	if (m_port < 0)
		return ERR_UNSUPPORTED;

	/* Zeroed: it has more fields than we set, and the kernel refuses
	 * or misbehaves on garbage in them
	 */
	struct spi_ioc_transfer spi;
	memset(&spi, 0, sizeof(spi));
	spi.tx_buf = (unsigned long)out_data;
	spi.rx_buf = (unsigned long)in_data;
	spi.len = len;
	spi.tx_nbits = 1;
	spi.rx_nbits = 1;
	spi.delay_usecs = 0; /* XXX Do we need a delay ? */
	spi.speed_hz = m_freq;
	spi.bits_per_word = m_bits;

	if (m_selected)
		spi.cs_change = true;

	int rc = ioctl(m_port, SPI_IOC_MESSAGE(1), &spi);
	if (rc < 0)
		return ERR_IO;
	return len; /* check if we can do better */
}

void Tdl::SPIDevLinux::deselect(void)
{
	if (m_port < 0 || m_selected == 0)
		return;
	m_selected--;

	/* Lower CS */
	if (m_selected == 0)
		transfer(NULL, NULL, 0);
}

int Tdl::SPIDevLinux::select(void)
{
	
	if (m_port < 0)
		return 0;
	m_selected++;
	return 0;
}
