/*
 * Inspired from Adafruit_SH1106
 */
#include <cmath>
#include <cstring>

#include "tdl_disp_SH1106.h"

using namespace Tdl;

/* Control byte. We don't use continuations */
#define SH1106_CTRL_CO		0x80
#define SH1106_CTRL_CMD		0x00
#define SH1106_CTRL_DATA	0x40

/* Command definitions */
#define SH1106_SETCONTRAST		0x81
#define SH1106_DISPLAYALLON_RESUME	0xA4
#define SH1106_DISPLAYALLON		0xA5
#define SH1106_NORMALDISPLAY		0xA6
#define SH1106_INVERTDISPLAY		0xA7
#define SH1106_DISPLAYOFF		0xAE
#define SH1106_DISPLAYON		0xAF
#define SH1106_SETDISPLAYOFFSET		0xD3
#define SH1106_SETCOMPINS		0xDA
#define SH1106_SETVCOMDETECT		0xDB
#define SH1106_SETDISPLAYCLOCKDIV	0xD5
#define SH1106_SETPRECHARGE		0xD9
#define SH1106_SETMULTIPLEX		0xA8
#define SH1106_SETLOWCOLUMN		0x00
#define SH1106_SETHIGHCOLUMN		0x10
#define SH1106_SETSTARTLINE		0x40
#define SH1106_MEMORYMODE		0x20
#define SH1106_COLUMNADDR		0x21
#define SH1106_PAGEADDR			0x22
#define SH1106_COMSCANINC		0xC0
#define SH1106_COMSCANDEC		0xC8
#define SH1106_SEGREMAP			0xA0
#define SH1106_CHARGEPUMP		0x8D
#define SH1106_SET_PAGE_ADDRESS		0xB0

Tdl::DispSH1106::DispSH1106(I2CDev *dev, GPIOPin reset_gpio, geometry_t geo, vcc_mode_t vcc,
			    uint8_t max_contrast)
: Display(geo_to_width(geo), geo_to_height(geo), fmt_mono,
	  Image::flag_can_read | Image::flag_buffered_display),
	  m_i2c(dev), m_reset_gpio(reset_gpio), m_geo(geo), m_vcc_mode(vcc),
	  m_level(255), m_max_contrast(max_contrast)
{
	/* We don't (yet) support 132 pixels wide displays, only 128. This is the
	 * the starting wire of the display. Might have to be adjusted per panel
	 * XXX Make it an argument ?
	 */
	m_start_col = 2;
	m_initialized = false;

	/* The default: Adafruit_SH1106's contrast for the panel */
	if (!m_max_contrast) {
		switch(geo) {
		default:
		case geo_128_64:
			m_max_contrast = vcc == vcc_external ? 0x9F : 0xCF;
			break;
		case geo_128_32:
			m_max_contrast = 0x8F;
			break;
		case geo_96_16:
			m_max_contrast = vcc == vcc_external ? 0x10 : 0xAF;
			break;
		}
	}
	m_pixbuf = nullptr;
	m_pixbuf_size = 0;
}

Tdl::DispSH1106::~DispSH1106()
{
	if (m_pixbuf)
		delete [] m_pixbuf;
}

int Tdl::DispSH1106::setup(bool on)
{
	/* We allocate an image buffer (once, setup() may be called again) */
	if (!m_pixbuf) {
		m_pixbuf_size = m_width * m_height / 8;
		m_pixbuf = new uint8_t[m_pixbuf_size];
		if (!m_pixbuf)
			return ERR_MEMORY;
	}
	memset(m_pixbuf, 0, m_pixbuf_size);

	init();

	/* init() left the panel off; contrast 0 keeps it so */
	if (on && m_level)
		display_enable(true);

	return 0;
}

void Tdl::DispSH1106::clear()
{
	if (m_pixbuf)
		memset(m_pixbuf, 0, m_pixbuf_size);
}

void Tdl::DispSH1106::__set_pixel(coord_t x, coord_t y, uint32_t p)
{
	uint8_t *buf, msk;

	/* The screen layout is ... funky.. each byte is a 1 pixel wide, 8 pixel tall
	 * column. Repeat for a whole "line" of those, then the next line of 8 etc...
	 */
	
	buf = &m_pixbuf[(y >> 3) * m_width + x];
	msk = (1 << (y & 7));
	if (p)
		(*buf) |= msk;
	else
		(*buf) &= ~msk;
}

uint32_t Tdl::DispSH1106::__get_pixel(coord_t x, coord_t y) const
{
	uint8_t *buf, msk;

	/* The screen layout is ... funky.. each byte is a 1 pixel wide, 8 pixel tall
	 * column. Repeat for a whole "line" of those, then the next line of 8 etc...
	 */
	
	buf = &m_pixbuf[(y >> 3) * m_width + x];
	msk = (1 << (y & 7));

	return ((*buf) & msk) ? 1 : 0;
}


void Tdl::DispSH1106::draw_image(const Image *img, coord_t x, coord_t y)
{
	/* XXX TODO: We can do a MUCH faster implementation by directly
	 * accessing the maps and using shifts & masks ... this is the
	 * really dumb version
	 */
	Display::draw_image(img, x, y);
}

void Tdl::DispSH1106::blend_image(const Image *img, coord_t x, coord_t y,
				  uint32_t bpix)
{
	/* XXX TODO: We can do a MUCH faster implementation by directly
	 * accessing the maps and using shifts & masks ... this is the
	 * really dumb version
	 */
	Display::blend_image(img, x, y, bpix);
}

void Tdl::DispSH1106::display_enable(bool enable)
{
	cmd(enable ? SH1106_DISPLAYON : SH1106_DISPLAYOFF);
}

#define CONTRAST_OFFSET		3

/* The level, 1 to 255, to a register value, 1 to m_max_contrast, in
 * steps of a constant ratio: brightness looks even that way. The ratio
 * is counted on the register plus CONTRAST_OFFSET, as register 0 is still
 * lit (tried on an SH1116 module, 2026-11-24). Level 0 turns the panel
 * off instead: 1 then, for init().
 */
uint8_t Tdl::DispSH1106::contrast_reg() const
{
	if (!m_level || m_max_contrast <= 1)
		return 1;

	float lo = 1 + CONTRAST_OFFSET, hi = m_max_contrast + CONTRAST_OFFSET;
	float reg = lo * powf(hi / lo, (m_level - 1) / 254.0f) - CONTRAST_OFFSET;

	return (uint8_t)(reg + 0.5f);
}

void Tdl::DispSH1106::set_contrast(uint8_t level)
{
	m_level = level;
	if (!m_initialized)
		return;
	if (level) {
		cmd(SH1106_SETCONTRAST);
		cmd(contrast_reg());
	}
	display_enable(level != 0);
}

void Tdl::DispSH1106::cmd(uint8_t c)
{
	uint8_t buf[2] = { SH1106_CTRL_CMD, c };
	m_i2c->write(buf, 2);
}

void Tdl::DispSH1106::init()
{
	if (m_reset_gpio.is_valid()) {
		m_reset_gpio.set(true);
		Tdl::sleep_ms(1);
		m_reset_gpio.set(false);
		Tdl::sleep_ms(10);
		m_reset_gpio.set(true);
		Tdl::sleep_ms(1);
	}

	/* Init sequence for 128x64 OLED module, based on Adafruit_SH1106 */
	cmd(SH1106_DISPLAYOFF);                    // 0xAE
	cmd(SH1106_SETDISPLAYCLOCKDIV);            // 0xD5
	cmd(0x80);                                 // the suggested ratio 0x80
	cmd(SH1106_SETMULTIPLEX);                  // 0xA8
	switch(m_geo) {
	case geo_128_64:
		cmd(0x3F);
		break;
	case geo_128_32:
		cmd(0x1F);
		break;
	case geo_96_16:
		cmd(0x0F);
		break;
	}
	cmd(SH1106_SETDISPLAYOFFSET);              // 0xD3
	cmd(0x00);                                 // no offset
	
	cmd(SH1106_SETSTARTLINE | 0x0);            // line #0 0x40
	cmd(SH1106_CHARGEPUMP);                    // 0x8D
	if (m_vcc_mode == vcc_external) 
		cmd(0x10);
	else 
		cmd(0x14);
	cmd(SH1106_MEMORYMODE);                    // 0x20
	cmd(0x00);                                 // 0x0 act like ks0108
	cmd(SH1106_SET_PAGE_ADDRESS | 0);          // start at page address 0
	cmd(SH1106_SEGREMAP | 0x1);
	cmd(SH1106_COMSCANDEC);
	cmd(SH1106_SETCOMPINS);                    // 0xDA
	cmd(m_geo == geo_128_64 ? 0x12 : 0x02);
	cmd(SH1106_SETCONTRAST);                   // 0x81
	cmd(contrast_reg());
	cmd(SH1106_SETPRECHARGE);                  // 0xd9
	if (m_vcc_mode == vcc_external) 
		cmd(0x22);
	else 
		cmd(0xF1);
	cmd(SH1106_SETVCOMDETECT);                 // 0xDB
	cmd(0x40);

	cmd(SH1106_DISPLAYALLON_RESUME);           // 0xA4
	cmd(SH1106_NORMALDISPLAY);                 // 0xA6
	clear();
	refresh();

	m_initialized = true;
}

void Tdl::DispSH1106::refresh(const Rect *r)
{
	uint8_t wr_cmd = SH1106_CTRL_DATA;
	coord_t x0, y0, x1, y1;

	if (!m_pixbuf || !refresh_area(r, &x0, &y0, &x1, &y1))
		return;

	/*
	 * The display is divided into "pages" which are blocks of 8 lines
	 *
	 * Within a page, each memory byte represents one column, ie, the MSB
	 * is the pixel on the first line of that row, the next bit is the
	 * pixel on the second line etc...
	 *
	 * Send the columns x0 to x1 of each page the area covers, each from
	 * its own address: the SH1106 doesn't wrap from page to page.
	 */
	unsigned int col = m_start_col + x0;

	for (unsigned int page = y0 >> 3; page <= (unsigned int)(y1 >> 3); page++) {
		cmd(SH1106_SET_PAGE_ADDRESS | page);
		cmd(SH1106_SETLOWCOLUMN | (col & 0xf));
		cmd(SH1106_SETHIGHCOLUMN | (col >> 4));
		m_i2c->cmd(&wr_cmd, 1, m_pixbuf + page * m_width + x0, x1 - x0 + 1);
	}
}
