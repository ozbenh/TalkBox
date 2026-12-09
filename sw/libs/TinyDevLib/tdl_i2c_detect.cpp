/*
 * Telling known I2C chips apart (tdl_i2c_detect.h)
 */
#include "tdl_i2c_detect.h"

/* The OLED controllers' control byte: what follows is commands, or RAM
 * data. A read returns RAM data if the last control byte written was
 * the data one (SH1106 datasheet, I2C protocol).
 */
#define OLED_COMMANDS		0x00
#define OLED_DATA		0x40

/* Page 0, column 0 */
static const uint8_t TOP_LEFT[] = { OLED_COMMANDS, 0xb0, 0x00, 0x10 };

/* Two bytes written at the top left, then read back. The datasheet asks
 * for a dummy read first on its parallel buses and doesn't say for I2C:
 * the bytes may come at offset 0 or 1
 */
static bool reads_back(Tdl::I2CDev *dev, uint8_t a, uint8_t b)
{
	const uint8_t data[] = { OLED_DATA, a, b };
	const uint8_t select = OLED_DATA;
	uint8_t got[3];

	if (dev->write(TOP_LEFT, sizeof(TOP_LEFT)) < 0 ||
	    dev->write(data, sizeof(data)) < 0 ||
	    dev->write(TOP_LEFT, sizeof(TOP_LEFT)) < 0 ||
	    dev->write_read(&select, 1, got, sizeof(got)) < 0)
		return false;
	return (got[0] == a && got[1] == b) || (got[1] == a && got[2] == b);
}

Tdl::I2CDisplay Tdl::i2c_detect_display(I2CDev *dev)
{
	/* A no-operation command: does anything answer? */
	static const uint8_t nop[] = { OLED_COMMANDS, 0xe3 };

	if (dev->write(nop, sizeof(nop)) < 0)
		return I2C_DISPLAY_NONE;

	/* Two patterns, so that a bus or a status byte stuck at some value
	 * can't pass for RAM
	 */
	if (reads_back(dev, 0xa5, 0x3c) && reads_back(dev, 0x5a, 0xc3))
		return I2C_DISPLAY_SH1106;
	return I2C_DISPLAY_SSD1306;
}
