#include <cstring>

#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>

#include "tdl_i2c_linux.h"

using namespace Tdl;

Tdl::I2CDevLinux::I2CDevLinux(uint8_t addr, const char * port)
	: I2CDev(addr), m_port(-1), m_port_path(port)
{ }

Tdl::I2CDevLinux::~I2CDevLinux()
{
	if (m_port >= 0)
		close(m_port);
}

int Tdl::I2CDevLinux::configure()
{
	m_port = open(m_port_path, O_RDWR);
	if (m_port < 0)
		return ERR_UNSUPPORTED;

	if (ioctl(m_port, I2C_SLAVE, m_addr))  {
		close(m_port);
		m_port = -1;
		return ERR_BUSY;
	}

	return 0;
}

int Tdl::I2CDevLinux::write(const uint8_t *data, size_t len)
{
	if (m_port < 0)
		return ERR_UNSUPPORTED;
	int rc = ::write(m_port, data, len);
	return (rc < 0) ? ERR_IO : rc;
}

int Tdl::I2CDevLinux::read(uint8_t *out_data, size_t len)
{
	if (m_port < 0)
		return ERR_UNSUPPORTED;
	int rc = ::read(m_port, out_data, len);
	return (rc < 0) ? ERR_IO : rc;
}

int Tdl::I2CDevLinux::cmd(const uint8_t *cmd, size_t cmd_len,
			   const uint8_t *data, size_t data_len)
{
	if (m_port < 0)
		return ERR_UNSUPPORTED;

	uint8_t buf[cmd_len + data_len];

	std::memcpy(buf, cmd, cmd_len);
	std::memcpy(buf + cmd_len, data, data_len);
	return write(buf, cmd_len + data_len);
}

int Tdl::I2CDevLinux::write_write(const uint8_t *cmd, size_t cmd_len,
				   const uint8_t *data, size_t data_len)
{
	if (m_port < 0)
		return ERR_UNSUPPORTED;

	struct i2c_msg msgs[2]  = {
		[0] = {
			.addr	= m_addr,
			.flags	= 0,
			.len	= (__u16)cmd_len,
			.buf	= (__u8 *)cmd,
		},
		[1] = {
			.addr	= m_addr,
			.flags	= 0,
			.len	= (__u16)data_len,
			.buf   	= (__u8 *)data,
		}
	};
	struct i2c_rdwr_ioctl_data idata = {
		.msgs	= msgs,
		.nmsgs	= 2,
	};
	int rc = ioctl(m_port, I2C_RDWR, (unsigned long)&idata);
	if (rc <= 0)
		return ERR_IO;

	/* We don't know exactly how much was transferred */
	return (rc < 2) ? cmd_len : (cmd_len + data_len);
}

int Tdl::I2CDevLinux::write_read(const uint8_t *cmd, size_t cmd_len,
				  uint8_t *out_data, size_t data_len)
{
	if (m_port < 0)
		return ERR_UNSUPPORTED;

	struct i2c_msg msgs[2]  = {
		[0] = {
			.addr	= m_addr,
			.flags	= 0,
			.len	= (__u16)cmd_len,
			.buf	= (__u8 *)cmd,
		},
		[1] = {
			.addr	= m_addr,
			.flags	= I2C_M_RD,
			.len	= (__u16)data_len,
			.buf   	= out_data,
		}
	};
	struct i2c_rdwr_ioctl_data idata = {
		.msgs	= msgs,
		.nmsgs	= 2,
	};
	int rc = ioctl(m_port, I2C_RDWR, (unsigned long)&idata);
	if (rc <= 0)
		return ERR_IO;

	/* We don't know exactly how much was transferred */
	return (rc < 2) ? cmd_len : (cmd_len + data_len);
}
