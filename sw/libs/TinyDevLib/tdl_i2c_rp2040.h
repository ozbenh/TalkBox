#ifndef _TDL_I2C_RP2040_H
#define _TDL_I2C_RP2040_H

#include <hardware/i2c.h>

#include "tdl_i2c.h"

namespace Tdl {


	class I2CDevRP2040 : public I2CDev {
	public:
		/* Note: I2C engine init and pin config is expected to be done
		 *       by the caller
		 */
		I2CDevRP2040(uint8_t addr, i2c_inst_t * port = i2c0,
			     unsigned int freq = 400000);
		~I2CDevRP2040();

		virtual int configure() { return 0; };

		virtual int write(const uint8_t *data, size_t len);
		virtual int read(uint8_t *out_data, size_t len);
		virtual int cmd(const uint8_t *cmd, size_t cmd_len,
				const uint8_t *data, size_t data_len);
		virtual int write_write(const uint8_t *cmd, size_t cmd_len,
					const uint8_t *data, size_t data_len);
		virtual int write_read(const uint8_t *cmd, size_t cmd_len,
				       uint8_t *out_data, size_t data_len);

	private:
		void setup();
	
		i2c_inst_t *	m_port;
		unsigned int	m_port_no;
		unsigned int	m_freq;

		static unsigned int s_cur_bauds[2];
	};

};

#endif /* _TDL_I2C_RP2040_H */
