/*
 * Inspired from Adafruit_SSD1351
 */
#include <cstring>

#include "tdl_disp_SSD1351.h"

using namespace Tdl;

/* Command definitions */
#define SSD1351_CMD_SETCOLUMN 0x15      ///< See datasheet
#define SSD1351_CMD_SETROW 0x75         ///< See datasheet
#define SSD1351_CMD_WRITERAM 0x5C       ///< See datasheet
#define SSD1351_CMD_READRAM 0x5D        ///< Not currently used
#define SSD1351_CMD_SETREMAP 0xA0       ///< See datasheet
#define SSD1351_CMD_STARTLINE 0xA1      ///< See datasheet
#define SSD1351_CMD_DISPLAYOFFSET 0xA2  ///< See datasheet
#define SSD1351_CMD_DISPLAYALLOFF 0xA4  ///< Not currently used
#define SSD1351_CMD_DISPLAYALLON 0xA5   ///< Not currently used
#define SSD1351_CMD_NORMALDISPLAY 0xA6  ///< See datasheet
#define SSD1351_CMD_INVERTDISPLAY 0xA7  ///< See datasheet
#define SSD1351_CMD_FUNCTIONSELECT 0xAB ///< See datasheet
#define SSD1351_CMD_DISPLAYOFF 0xAE     ///< See datasheet
#define SSD1351_CMD_DISPLAYON 0xAF      ///< See datasheet
#define SSD1351_CMD_PRECHARGE 0xB1      ///< See datasheet
#define SSD1351_CMD_DISPLAYENHANCE 0xB2 ///< Not currently used
#define SSD1351_CMD_CLOCKDIV 0xB3       ///< See datasheet
#define SSD1351_CMD_SETVSL 0xB4         ///< See datasheet
#define SSD1351_CMD_SETGPIO 0xB5        ///< See datasheet
#define SSD1351_CMD_PRECHARGE2 0xB6     ///< See datasheet
#define SSD1351_CMD_SETGRAY 0xB8        ///< Not currently used
#define SSD1351_CMD_USELUT 0xB9         ///< Not currently used
#define SSD1351_CMD_PRECHARGELEVEL 0xBB ///< Not currently used
#define SSD1351_CMD_VCOMH 0xBE          ///< See datasheet
#define SSD1351_CMD_CONTRASTABC 0xC1    ///< See datasheet
#define SSD1351_CMD_CONTRASTMASTER 0xC7 ///< See datasheet
#define SSD1351_CMD_MUXRATIO 0xCA       ///< See datasheet
#define SSD1351_CMD_COMMANDLOCK 0xFD    ///< See datasheet
#define SSD1351_CMD_HORIZSCROLL 0x96    ///< Not currently used
#define SSD1351_CMD_STOPSCROLL 0x9E     ///< Not currently used
#define SSD1351_CMD_STARTSCROLL 0x9F    ///< Not currently used

Tdl::DispSSD1351::DispSSD1351(SPIDev *dev, GPIOPin dc_gpio, coord_t width, coord_t height,
			      GPIOPin reset_gpio)
	: DispSPICommon(dev, width, height, fmt_16bpp, dc_gpio, reset_gpio)
{ }

Tdl::DispSSD1351::~DispSSD1351()
{ }

int Tdl::DispSSD1351::setup(bool on)
{
	if (m_width < 0 || m_width > 128 ||
	    m_height < 0 || m_height > 128)
		return ERR_PARAM;

	reset();

	/* From Adafruit library */
	static const uint8_t init_list[] = {
		SSD1351_CMD_COMMANDLOCK,
		1, // Set command lock, 1 arg
		0x12,
		SSD1351_CMD_COMMANDLOCK,
		1, // Set command lock, 1 arg
		0xB1,
		SSD1351_CMD_DISPLAYOFF,
		0, // Display off, no args
		SSD1351_CMD_CLOCKDIV,
		1,
		0xF1, // 7:4 = Oscillator Freq, 3:0 = CLK Div Ratio (A[3:0]+1 = 1..16)
		SSD1351_CMD_MUXRATIO,
		1,
		127,
		SSD1351_CMD_DISPLAYOFFSET,
		1,
		0x0,
		SSD1351_CMD_SETGPIO,
		1,
		0x00,
		SSD1351_CMD_FUNCTIONSELECT,
		1,
		0x01, // internal (diode drop)
		SSD1351_CMD_PRECHARGE,
		1,
		0x32,
		SSD1351_CMD_VCOMH,
		1,
		0x05,
		SSD1351_CMD_NORMALDISPLAY,
		0,
		SSD1351_CMD_CONTRASTABC,
		3,
		0xC8,
		0x80,
		0xC8,
		SSD1351_CMD_CONTRASTMASTER,
		1,
		0x0F,
		SSD1351_CMD_SETVSL,
		3,
		0xA0,
		0xB5,
		0x55,
		SSD1351_CMD_PRECHARGE2,
		1,
		0x01,
	};

	int rc = commands(init_list, sizeof(init_list));
	if (rc)
		return rc;

	/* We don't yet handle rotation, use default
	 *
	 * madctl bits:
	 *   6,7  Color depth (01 = 64K)
	 *     5  Odd/even split COM (0: disable, 1: enable)
	 *     4  Scan direction (0: top-down, 1: bottom-up)
	 *     3  Reserved
	 *     2  Color remap (0: A->B->C, 1: C->B->A)
	 *     1  Column remap (0: 0-127, 1: 127-0)
	 *     0  Address increment (0: horizontal, 1: vertical)
	 */
	uint8_t madctl = 0b01100100; // 64K, enable split, CBA

	/* No rotation */
	madctl |= 0b00010000;

	command(SSD1351_CMD_SETREMAP, &madctl, 1);
	uint8_t startline = m_height;
	command(SSD1351_CMD_STARTLINE, &startline, 1);

	clear();
	display_enable(on);

	return 0;
}

void Tdl::DispSSD1351::display_enable(bool enable)
{
	command(enable ? SSD1351_CMD_DISPLAYON : SSD1351_CMD_DISPLAYOFF);
}

int Tdl::DispSSD1351::set_window(coord_t x, coord_t y, coord_t w, coord_t h)
{
	uint8_t seq[] = {
		SSD1351_CMD_SETCOLUMN, 2, (uint8_t)x, (uint8_t)(x + w - 1),
		SSD1351_CMD_SETROW, 2, (uint8_t)y, (uint8_t)(y + h - 1),
		SSD1351_CMD_WRITERAM, 0,
	};
	return commands(seq, sizeof(seq));
}
