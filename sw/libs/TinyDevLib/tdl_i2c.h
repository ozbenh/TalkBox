#ifndef _TDL_I2C_H
#define _TDL_I2C_H

#include "tdl_common.h"

namespace Tdl {

	/* Abstract base class */
	class I2CDev {
	public:
		/* This is needed for implementation to be able to return an
		 * error at initialization without exceptions thrown by the
		 * constructor as TDL doesn't use exceptions
		 */
		virtual int configure() = 0;

		/* Simple write with stop. Returns number of bytes processed or ERR_IO on error/nak */
		virtual int write(const uint8_t *data, size_t len) = 0;

		/* Simple read with stop. Returns number of bytes processed or ERR_IO on error/nak */
		virtual int read(uint8_t *out_data, size_t len) = 0;

		/* Command write (no restart). Returns total number of bytes processed
		 * (basically a single write of command + data)
		 * or ERR_IO on error/nak
		 */
		virtual int cmd(const uint8_t *cmd, size_t cmd_len,
				const uint8_t *data, size_t data_len) = 0;

		/* Combo write+write (with restart). Returns total number of bytes processed
		 * or ERR_IO on error/nak
		 */
		virtual int write_write(const uint8_t *cmd, size_t cmd_len,
					const uint8_t *data, size_t data_len) = 0;

		/* Combo write+read (with restart). Returns total number of bytes processed
		 * or ERR_IO on error/nak
		 */
		virtual int write_read(const uint8_t *cmd, size_t cmd_len,
				       uint8_t *out_data, size_t data_len) = 0;

	protected:
		/* For use by subclasses */
		I2CDev(uint8_t addr) : m_addr(addr) {};

		uint8_t m_addr;
	};

};

#endif /* _TDL_I2C_H */
