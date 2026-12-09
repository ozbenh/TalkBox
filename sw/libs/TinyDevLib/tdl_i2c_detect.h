/*
 * Telling known I2C chips apart, when several answer at the same address
 */
#ifndef _TDL_I2C_DETECT_H
#define _TDL_I2C_DETECT_H

#include "tdl_i2c.h"

namespace Tdl {
	enum I2CDisplay {
		I2C_DISPLAY_NONE,	/* nothing answers */
		I2C_DISPLAY_SSD1306,	/* an SSD1306, or an SSD1315 (the same driver) */
		I2C_DISPLAY_SH1106,
	};

	/* The OLED controller on dev. Both answer at 0x3c or 0x3d; the
	 * SH1106 reads its display RAM back over I2C, the SSD1306 doesn't.
	 * Writes two bytes at the top left of the display RAM: call it
	 * before the driver's setup(), which clears it.
	 */
	I2CDisplay i2c_detect_display(I2CDev *dev);
};

#endif /* _TDL_I2C_DETECT_H */
