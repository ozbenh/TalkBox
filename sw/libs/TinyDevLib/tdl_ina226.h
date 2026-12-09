/*
 * Driver for TI's INA226, a current and power monitor on I2C
 *
 * The chip measures the voltage across a shunt resistor, and the bus voltage on its VBUS pin.
 * The driver reads both as they are. The caller knows the shunt's value and works out the
 * current and the power from them.
 */
#ifndef _TDL_INA226_H
#define _TDL_INA226_H

#include <cstdint>

#include "tdl_common.h"
#include "tdl_i2c.h"

namespace Tdl {

	class INA226 {
	public:
		/* The caller keeps dev for as long as the object lives */
		INA226(I2CDev *dev);

		/* Check that the chip answers with TI's manufacturer ID, then start it
		 * measuring both voltages continuously. Each reading is the average of 64
		 * conversions of 1.1 ms, so both readings change every 141 ms. Returns
		 * ERR_NOT_FOUND if no INA226 answers.
		 */
		int setup();

		/* Read the last shunt voltage, in uV (negative when the current flows from
		 * IN- to IN+)
		 */
		int read_shunt_uv(int32_t *uv);

		/* Read the last bus voltage, in mV */
		int read_bus_mv(uint32_t *mv);

	private:
		int read_reg(uint8_t reg, uint16_t *val);
		int write_reg(uint8_t reg, uint16_t val);

		I2CDev *	m_dev;
	};

};

#endif /* _TDL_INA226_H */
