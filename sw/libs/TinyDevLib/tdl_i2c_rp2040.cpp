#include <cstring>

#include "tdl_i2c_rp2040.h"

using namespace Tdl;

unsigned int Tdl::I2CDevRP2040::s_cur_bauds[2] = {0, 0};

Tdl::I2CDevRP2040::I2CDevRP2040(uint8_t addr, i2c_inst_t * port, unsigned int freq)
	: I2CDev(addr), m_port(port), m_freq(freq)
{
	m_port_no = i2c_hw_index(port);
}

Tdl::I2CDevRP2040::~I2CDevRP2040()
{
}

void Tdl::I2CDevRP2040::setup()
{
	if (m_port_no <= 1 && s_cur_bauds[m_port_no] != m_freq) {
		s_cur_bauds[m_port_no] = m_freq;
		i2c_set_baudrate(m_port, m_freq);
	}
}

int Tdl::I2CDevRP2040::write(const uint8_t *data, size_t len)
{
	int rc;

	setup();

	rc = i2c_write_blocking(m_port, m_addr, data, len, false);
	return rc > 0 ? rc : ERR_IO;
}

int Tdl::I2CDevRP2040::read(uint8_t *out_data, size_t len)
{
	int rc;

	setup();

	rc = i2c_read_blocking(m_port, m_addr, out_data, len, false);
	return rc > 0 ? rc : ERR_IO;
}

int Tdl::I2CDevRP2040::cmd(const uint8_t *cmd, size_t cmd_len,
			   const uint8_t *data, size_t data_len)
{
	int rc;

	setup();

	/* RP2040 doesn't seem to have a simple way to do this with the
	 * basic SDK functions so let's double buffer and cry. We're using
	 * the stack... let's hope nobody calls us with LARGE number. If
	 * this becomes an issue, either find a low-level way of doing this
	 * without the bufferring, or allocate a buffer dynamically (but
	 * let's not allocate/free on every command ...)
	 */
	uint8_t buf[cmd_len + data_len];

	std::memcpy(buf, cmd, cmd_len);
	std::memcpy(buf + cmd_len, data, data_len);
	rc = i2c_write_blocking(m_port, m_addr, buf, cmd_len + data_len, false);
	return rc > 0 ? rc : ERR_IO;
}
\
int Tdl::I2CDevRP2040::write_write(const uint8_t *cmd, size_t cmd_len,
				   const uint8_t *data, size_t data_len)
{
	int rc_c, rc_d;

	setup();

	rc_c = i2c_write_blocking(m_port, m_addr, cmd, cmd_len, true);
	if (rc_c < 0)
		return ERR_IO;
	rc_d = i2c_write_blocking(m_port, m_addr, data, data_len, false);
	return rc_d > 0 ? (rc_c + rc_d) : ERR_IO;
}

int Tdl::I2CDevRP2040::write_read(const uint8_t *cmd, size_t cmd_len,
				  uint8_t *out_data, size_t data_len)
{
	int rc_c, rc_d;

	setup();

	rc_c = i2c_write_blocking(m_port, m_addr, cmd, cmd_len, true);
	if (rc_c < 0)
		return ERR_IO;
	rc_d = i2c_read_blocking(m_port, m_addr, out_data, data_len, false);
	return rc_d > 0 ? (rc_c + rc_d) : ERR_IO;
}
