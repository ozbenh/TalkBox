#include <cstring>

#include "tdl_spi_rp2040.h"

#include <hardware/gpio.h>

using namespace Tdl;

SPIDevRP2040::hw_config_t SPIDevRP2040::s_hw_configs[MAX_HW_CONFIGS];

Tdl::SPIDevRP2040::SPIDevRP2040(int cs_pin, spi_inst_t * port)
	: m_port(port), m_cs(cs_pin)
{
	/* Mark unconfigured */
	m_config.freq = 0;

	m_port_no = spi_get_index(port);

	m_selected = 0;
}

int Tdl::SPIDevRP2040::configure(unsigned int freq, bit_order_t bit_order,
				 mode_t mode)
{
	/* The hardware only supports MSB first */
	if (bit_order != msb_first)
		return ERR_UNSUPPORTED;
	/* In mode 0, we don't support HW CS */
	if (mode == mode_0 && m_cs < 0)
		return ERR_UNSUPPORTED;
	
	m_config.freq = freq;
	m_config.mode = mode;

	return setup(true);
}

Tdl::SPIDevRP2040::~SPIDevRP2040()
{
}

int Tdl::SPIDevRP2040::setup(bool force)
{
	if (m_port_no >= MAX_HW_CONFIGS || m_config.freq == 0)
		return ERR_UNSUPPORTED;
	hw_config_t &cur = s_hw_configs[m_port_no];
	if (force ||
	    cur.mode != m_config.mode ||
	    cur.freq != m_config.freq) {
		spi_set_baudrate(m_port, m_config.freq);
		switch(m_config.mode) {
		case mode_3:
			spi_set_format(m_port, 8, SPI_CPOL_1, SPI_CPHA_1, SPI_MSB_FIRST);
			break;
		case mode_2:
			spi_set_format(m_port, 8, SPI_CPOL_1, SPI_CPHA_0, SPI_MSB_FIRST);
			break;
		case mode_1:
			spi_set_format(m_port, 8, SPI_CPOL_0, SPI_CPHA_1, SPI_MSB_FIRST);
			break;			
		case mode_0:
		default:
			spi_set_format(m_port, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
			break;
		}
	}
	cur = m_config;
	return 0;
}

int Tdl::SPIDevRP2040::write(const uint8_t *data, size_t len)
{
	int rc;

	if (setup() != 0)
		return ERR_UNSUPPORTED;
	select();

#if 0
	if (1) {
		printf("SPI write %d bytes: ");
		for (int i = 0; i < len; i++)
			printf("%02x ", data[i]);
		printf("\n");
	}
#endif
	rc = spi_write_blocking(m_port, data, len);
	deselect();
	return rc < 0 ? ERR_IO : rc;
}

int Tdl::SPIDevRP2040::read(uint8_t *out_data, size_t len, uint8_t send_val)
{
	int rc;

	if (setup() != 0)
		return ERR_UNSUPPORTED;
	select();
	rc = spi_read_blocking(m_port, send_val, out_data, len);
	deselect();
	return rc < 0 ? ERR_IO : rc;
}

int Tdl::SPIDevRP2040::cmd(const uint8_t *cmd, size_t cmd_len,
			   const uint8_t *data, size_t data_len)
{
	int rc0, rc1 = 0;

	if (setup() != 0)
		return ERR_UNSUPPORTED;

	/* If we have manual CS control, we just do two consecutive transfers */
	if (m_cs >= 0) {
		select();
		rc0 = spi_write_blocking(m_port, cmd, cmd_len);
		if (rc0 >= 0)
			rc1 = spi_write_blocking(m_port, data, data_len);
		deselect();
		if (rc0 < 0 || rc1 < 0)
			return ERR_IO;
		return rc0 + rc1;
	}

	/* Otherwise, double buffer */
	uint8_t buf[cmd_len + data_len];
	std::memcpy(buf, cmd, cmd_len);
	std::memcpy(buf + cmd_len, data, data_len);
	return write(buf, cmd_len + data_len);
}

int Tdl::SPIDevRP2040::transfer(const uint8_t *out_data, uint8_t *in_data, size_t len)
{
	int rc;

	if (setup() != 0)
		return ERR_UNSUPPORTED;
	
	select();
	rc = spi_write_read_blocking(m_port, out_data, in_data, len);
	deselect();
	return rc < 0 ? ERR_IO : rc;
}

inline void Tdl::SPIDevRP2040::__deselect(void)
{
	if (m_cs < 0 || m_selected)
		return;
	asm volatile("nop \n nop \n nop");
	gpio_put(m_cs, 1);
	asm volatile("nop \n nop \n nop");
}

inline int Tdl::SPIDevRP2040::__select(void)
{
	if (m_cs < 0 || m_selected)
		return 0;
	asm volatile("nop \n nop \n nop");
	gpio_put(m_cs, 0);
	asm volatile("nop \n nop \n nop");
	return 0;
}

void Tdl::SPIDevRP2040::deselect(void)
{
	if (m_cs < 0 || m_selected == 0)
		return;
	m_selected--;
	__deselect();
}

int Tdl::SPIDevRP2040::select(void)
{
	if (m_cs < 0)
		return 0;
	__select();
	m_selected++;
	return 0;
}
