#ifndef _TDL_I2C_LINUX_H
#define _TDL_I2C_LINUX_H

#include "tdl_i2c.h"

namespace Tdl {


	class I2CDevLinux : public I2CDev {
	public:
		/* Note: This uses the kernel driver. The bus speed is set
		 *       via the device-tree, Linux doesn't have an ioctl
		 *       API to control it
		 */
		I2CDevLinux(uint8_t addr, const char * port = "/dev/i2c-0");
		~I2CDevLinux();

		virtual int configure();
		virtual int write(const uint8_t *data, size_t len);
		virtual int read(uint8_t *out_data, size_t len);
		virtual int cmd(const uint8_t *cmd, size_t cmd_len,
				const uint8_t *data, size_t data_len);
		virtual int write_write(const uint8_t *cmd, size_t cmd_len,
					const uint8_t *data, size_t data_len);
		virtual int write_read(const uint8_t *cmd, size_t cmd_len,
				       uint8_t *out_data, size_t data_len);

	private:
		int		m_port;
		const char *	m_port_path;
	};

};

#endif /* _TDL_I2C_LINUX_H */
