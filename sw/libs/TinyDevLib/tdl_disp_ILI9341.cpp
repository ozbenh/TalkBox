/*
 * Inspired from Adafruit_ILI9341
 */
#include <cstring>

#include "tdl_disp_ILI9341.h"

#define ILI9341_TFTWIDTH	240 	///< ILI9341 max TFT width
#define ILI9341_TFTHEIGHT	320 	///< ILI9341 max TFT height

#define ILI9341_NOP		0x00	///< No-op register
#define ILI9341_SWRESET		0x01	///< Software reset register
#define ILI9341_RDDID		0x04	///< Read display identification information
#define ILI9341_RDDST		0x09	///< Read Display Status

#define ILI9341_SLPIN		0x10	///< Enter Sleep Mode
#define ILI9341_SLPOUT		0x11	///< Sleep Out
#define ILI9341_PTLON		0x12	///< Partial Mode ON
#define ILI9341_NORON		0x13	///< Normal Display Mode ON

#define ILI9341_RDMODE		0x0A    ///< Read Display Power Mode
#define ILI9341_RDMADCTL	0x0B	///< Read Display MADCTL
#define ILI9341_RDPIXFMT	0x0C	///< Read Display Pixel Format
#define ILI9341_RDIMGFMT	0x0D	///< Read Display Image Format
#define ILI9341_RDSELFDIAG	0x0F	///< Read Display Self-Diagnostic Result

#define ILI9341_INVOFF		0x20	///< Display Inversion OFF
#define ILI9341_INVON		0x21	///< Display Inversion ON
#define ILI9341_GAMMASET	0x26	///< Gamma Set
#define ILI9341_DISPOFF		0x28	///< Display OFF
#define ILI9341_DISPON		0x29	///< Display ON

#define ILI9341_CASET		0x2A	///< Column Address Set
#define ILI9341_PASET		0x2B	///< Page Address Set
#define ILI9341_RAMWR		0x2C	///< Memory Write
#define ILI9341_RAMRD		0x2E	///< Memory Read

#define ILI9341_PTLAR		0x30	///< Partial Area
#define ILI9341_VSCRDEF		0x33	///< Vertical Scrolling Definition
#define ILI9341_MADCTL		0x36	///< Memory Access Control
#define ILI9341_VSCRSADD	0x37	///< Vertical Scrolling Start Address
#define ILI9341_PIXFMT		0x3A	///< COLMOD: Pixel Format Set

#define ILI9341_FRMCTR1        	0xB1	///< Frame Rate Control (In Normal Mode/Full Colors)
#define ILI9341_FRMCTR2		0xB2	///< Frame Rate Control (In Idle Mode/8 colors)
#define ILI9341_FRMCTR3		0xB3	///< Frame Rate control (In Partial Mode/Full Colors)
#define ILI9341_INVCTR		0xB4	///< Display Inversion Control
#define ILI9341_DFUNCTR		0xB6	///< Display Function Control

#define ILI9341_PWCTR1		0xC0	///< Power Control 1
#define ILI9341_PWCTR2		0xC1	///< Power Control 2
#define ILI9341_PWCTR3		0xC2	///< Power Control 3
#define ILI9341_PWCTR4		0xC3	///< Power Control 4
#define ILI9341_PWCTR5		0xC4	///< Power Control 5
#define ILI9341_VMCTR1		0xC5	///< VCOM Control 1
#define ILI9341_VMCTR2		0xC7	///< VCOM Control 2

#define ILI9341_RDID1		0xDA	///< Read ID 1
#define ILI9341_RDID2		0xDB	///< Read ID 2
#define ILI9341_RDID3		0xDC	///< Read ID 3
#define ILI9341_RDID4		0xDD	///< Read ID 4

#define ILI9341_GMCTRP1		0xE0	///< Positive Gamma Correction
#define ILI9341_GMCTRN1		0xE1	///< Negative Gamma Correction

#define ILI9341_PWCTR6     	0xFC	///??

/* MADCTL register */
#define MADCTL_MY 0x80  ///< Bottom to top
#define MADCTL_MX 0x40  ///< Right to left
#define MADCTL_MV 0x20  ///< Reverse Mode
#define MADCTL_ML 0x10  ///< LCD refresh Bottom to top
#define MADCTL_RGB 0x00 ///< Red-Green-Blue pixel order
#define MADCTL_BGR 0x08 ///< Blue-Green-Red pixel order
#define MADCTL_MH 0x04  ///< LCD refresh right to left

using namespace Tdl;

/* Command definitions */

Tdl::DispILI9341::DispILI9341(SPIDev *dev, GPIOPin dc_gpio, coord_t width, coord_t height,
			      GPIOPin reset_gpio)
	: DispSPICommon(dev, width, height, fmt_16bpp, dc_gpio, reset_gpio)
{ }

Tdl::DispILI9341::~DispILI9341()
{ }

int Tdl::DispILI9341::setup(bool on)
{
	if (m_width < 0 || m_width > 240 || m_height < 0 || m_height > 320)
		return ERR_PARAM;

	reset();
	if (!m_reset.is_valid())
		command(ILI9341_SWRESET);

	/* The chip ignores commands for a while after either kind of reset */
	Tdl::sleep_ms(150);

	/* From Adafruit library */
	static const uint8_t init_list[] = {
		0xEF, 3, 0x03, 0x80, 0x02,
		0xCF, 3, 0x00, 0xC1, 0x30,
		0xED, 4, 0x64, 0x03, 0x12, 0x81,
		0xE8, 3, 0x85, 0x00, 0x78,
		0xCB, 5, 0x39, 0x2C, 0x00, 0x34, 0x02,
		0xF7, 1, 0x20,
		0xEA, 2, 0x00, 0x00,
		ILI9341_PWCTR1  , 1, 0x23,             // Power control VRH[5:0]
		ILI9341_PWCTR2  , 1, 0x10,             // Power control SAP[2:0];BT[3:0]
		ILI9341_VMCTR1  , 2, 0x3e, 0x28,       // VCM control
		ILI9341_VMCTR2  , 1, 0x86,             // VCM control2
		ILI9341_MADCTL  , 1, 0x48,             // Memory Access Control
		ILI9341_VSCRSADD, 1, 0x00,             // Vertical scroll zero
		ILI9341_PIXFMT  , 1, 0x55,
		ILI9341_FRMCTR1 , 2, 0x00, 0x18,
		ILI9341_DFUNCTR , 3, 0x08, 0x82, 0x27, // Display Function Control
		0xF2, 1, 0x00,                         // 3Gamma Function Disable
		ILI9341_GAMMASET , 1, 0x01,             // Gamma curve selected
		ILI9341_GMCTRP1 , 15, 0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, // Set Gamma
		0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00,
		ILI9341_GMCTRN1 , 15, 0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, // Set Gamma
		0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F,
		ILI9341_SLPOUT  , 0x80,                // Exit Sleep
		ILI9341_DISPON  , 0x80,                // Display on
	};

	int rc = commands(init_list, sizeof(init_list));
	if (rc)
		return rc;

	/* We don't yet handle rotation, use default */
	uint8_t madctl = MADCTL_MX | MADCTL_BGR;
	command(ILI9341_MADCTL, &madctl, 1);

	clear();
	display_enable(on);

	return 0;
}

void Tdl::DispILI9341::display_enable(bool enable)
{
	command(enable ? ILI9341_DISPON : ILI9341_DISPOFF);
}

int Tdl::DispILI9341::set_window(coord_t x, coord_t y, coord_t w, coord_t h)
{
	const uint16_t col[2] = { cpu_to_be16(x), cpu_to_be16(x + w - 1) };
	const uint16_t row[2] = { cpu_to_be16(y), cpu_to_be16(y + h - 1) };

	m_spi->select();
	command(ILI9341_CASET, (const uint8_t *)col, 4); // Column address set
	command(ILI9341_PASET, (const uint8_t *)row, 4); // Row address set
	command(ILI9341_RAMWR);				 // Write to RAM
	m_spi->deselect();
	
	return 0;
}
