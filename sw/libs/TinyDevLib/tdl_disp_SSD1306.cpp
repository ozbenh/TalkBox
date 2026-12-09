/*
 * Inspired from Adafruit_SSD1306
 */
#include <cmath>
#include <cstring>

#include "tdl_disp_SSD1306.h"

using namespace Tdl;

/* Control byte. We don't use continuations, so everything that follows
 * it in a transfer is of the same kind (all commands or all data)
 */
#define SSD1306_CTRL_CMD		0x00
#define SSD1306_CTRL_DATA		0x40

/* Command definitions */
#define SSD1306_MEMORYMODE		0x20
#define SSD1306_COLUMNADDR		0x21
#define SSD1306_PAGEADDR		0x22
#define SSD1306_DEACTIVATE_SCROLL	0x2E
#define SSD1306_SETSTARTLINE		0x40
#define SSD1306_SETCONTRAST		0x81
#define SSD1306_CHARGEPUMP		0x8D
#define SSD1306_SEGREMAP		0xA0
#define SSD1306_DISPLAYALLON_RESUME	0xA4
#define SSD1306_DISPLAYALLON		0xA5
#define SSD1306_NORMALDISPLAY		0xA6
#define SSD1306_INVERTDISPLAY		0xA7
#define SSD1306_SETMULTIPLEX		0xA8
#define SSD1306_DISPLAYOFF		0xAE
#define SSD1306_DISPLAYON		0xAF
#define SSD1306_COMSCANINC		0xC0
#define SSD1306_COMSCANDEC		0xC8
#define SSD1306_SETDISPLAYOFFSET	0xD3
#define SSD1306_SETDISPLAYCLOCKDIV	0xD5
#define SSD1306_SETPRECHARGE		0xD9
#define SSD1306_SETCOMPINS		0xDA
#define SSD1306_SETVCOMDETECT		0xDB

Tdl::DispSSD1306::DispSSD1306(I2CDev *dev, GPIOPin reset_gpio, geometry_t geo, vcc_mode_t vcc,
			      uint8_t max_contrast)
: Display(geo_to_width(geo), geo_to_height(geo), fmt_mono,
	  Image::flag_can_read | Image::flag_buffered_display),
	  m_i2c(dev), m_reset_gpio(reset_gpio), m_geo(geo), m_vcc_mode(vcc),
	  m_level(255), m_max_contrast(max_contrast), m_initialized(false),
	  m_pixbuf(nullptr), m_pixbuf_size(0)
{
	bool ext_vcc = (vcc == vcc_external);

	/* The default: Adafruit_SSD1306's contrast for the panel */
	if (m_max_contrast)
		return;
	switch(geo) {
	default:
	case geo_128_64:
		m_max_contrast = ext_vcc ? 0x9F : 0xCF;
		break;
	case geo_128_32:
		m_max_contrast = 0x8F;
		break;
	case geo_96_16:
		m_max_contrast = ext_vcc ? 0x10 : 0xAF;
		break;
	}
}

Tdl::DispSSD1306::~DispSSD1306()
{
	if (m_pixbuf)
		delete [] m_pixbuf;
}

int Tdl::DispSSD1306::setup(bool on)
{
	/* We allocate an image buffer */
	if (!m_pixbuf) {
		m_pixbuf_size = m_width * m_height / 8;
		m_pixbuf = new uint8_t[m_pixbuf_size];
		if (!m_pixbuf)
			return ERR_MEMORY;
	}
	memset(m_pixbuf, 0, m_pixbuf_size);

	int rc = init();
	if (rc)
		return rc;
	m_initialized = true;

	/* Wipe whatever garbage is in the display RAM before turning it on */
	refresh();

	/* init() left the panel off; contrast 0 keeps it so */
	if (on && m_level)
		display_enable(true);

	return 0;
}

void Tdl::DispSSD1306::clear()
{
	if (m_pixbuf)
		memset(m_pixbuf, 0, m_pixbuf_size);
}

void Tdl::DispSSD1306::__set_pixel(coord_t x, coord_t y, uint32_t p)
{
	uint8_t *buf, msk;

	/* Same layout as the display RAM: each byte is a 1 pixel wide, 8 pixel
	 * tall column, LSB at the top. Repeat for a whole "page" of those (8
	 * lines), then the next page etc...
	 */
	buf = &m_pixbuf[(y >> 3) * m_width + x];
	msk = (1 << (y & 7));
	if (p)
		(*buf) |= msk;
	else
		(*buf) &= ~msk;
}

uint32_t Tdl::DispSSD1306::__get_pixel(coord_t x, coord_t y) const
{
	uint8_t *buf, msk;

	buf = &m_pixbuf[(y >> 3) * m_width + x];
	msk = (1 << (y & 7));

	return ((*buf) & msk) ? 1 : 0;
}

void Tdl::DispSSD1306::display_enable(bool enable)
{
	const uint8_t c = enable ? SSD1306_DISPLAYON : SSD1306_DISPLAYOFF;
	cmds(&c, 1);
}

#define CONTRAST_OFFSET		3

/* The level, 1 to 255, to a register value, 1 to m_max_contrast, in
 * steps of a constant ratio: brightness looks even that way. The ratio
 * is counted on the register plus CONTRAST_OFFSET, as register 0 is still
 * lit (tried on an SH1116 module, 2026-11-24). Level 0 turns the panel
 * off instead: 1 then, for init().
 */
uint8_t Tdl::DispSSD1306::contrast_reg() const
{
	if (!m_level || m_max_contrast <= 1)
		return 1;

	float lo = 1 + CONTRAST_OFFSET, hi = m_max_contrast + CONTRAST_OFFSET;
	float reg = lo * powf(hi / lo, (m_level - 1) / 254.0f) - CONTRAST_OFFSET;

	return (uint8_t)(reg + 0.5f);
}

void Tdl::DispSSD1306::set_contrast(uint8_t level)
{
	m_level = level;
	if (!m_initialized)
		return;
	if (level) {
		const uint8_t seq[] = { SSD1306_SETCONTRAST, contrast_reg() };
		cmds(seq, sizeof(seq));
	}
	display_enable(level != 0);
}

void Tdl::DispSSD1306::set_invert(bool invert)
{
	const uint8_t c = invert ? SSD1306_INVERTDISPLAY : SSD1306_NORMALDISPLAY;
	cmds(&c, 1);
}

/* Send a list of command bytes (commands and their arguments) in a single
 * transfer. Returns 0 or a negative error
 */
int Tdl::DispSSD1306::cmds(const uint8_t *list, size_t len)
{
	const uint8_t ctrl = SSD1306_CTRL_CMD;
	int rc = m_i2c->cmd(&ctrl, 1, list, len);
	return rc < 0 ? rc : 0;
}

int Tdl::DispSSD1306::init()
{
	bool ext_vcc = (m_vcc_mode == vcc_external);
	uint8_t compins;

	if (m_reset_gpio.is_valid()) {
		m_reset_gpio.set(true);
		Tdl::sleep_ms(1);
		m_reset_gpio.set(false);
		Tdl::sleep_ms(10);
		m_reset_gpio.set(true);
		Tdl::sleep_ms(1);
	}

	/* Panel specific settings, based on Adafruit_SSD1306 */
	switch(m_geo) {
	default:
	case geo_128_64:
		compins = 0x12;
		break;
	case geo_128_32:
	case geo_96_16:
		compins = 0x02;
		break;
	}

	const uint8_t init_list[] = {
		SSD1306_DISPLAYOFF,
		SSD1306_SETDISPLAYCLOCKDIV,	0x80,	// the suggested ratio 0x80
		SSD1306_SETMULTIPLEX,		(uint8_t)(m_height - 1),
		SSD1306_SETDISPLAYOFFSET,	0x00,	// no offset
		SSD1306_SETSTARTLINE | 0x0,		// line #0
		SSD1306_CHARGEPUMP,		(uint8_t)(ext_vcc ? 0x10 : 0x14),
		SSD1306_MEMORYMODE,		0x00,	// horizontal addressing
		SSD1306_SEGREMAP | 0x1,
		SSD1306_COMSCANDEC,
		SSD1306_SETCOMPINS,		compins,
		SSD1306_SETCONTRAST,		contrast_reg(),
		SSD1306_SETPRECHARGE,		(uint8_t)(ext_vcc ? 0x22 : 0xF1),
		SSD1306_SETVCOMDETECT,		0x40,
		SSD1306_DISPLAYALLON_RESUME,
		SSD1306_NORMALDISPLAY,
		SSD1306_DEACTIVATE_SCROLL,
	};

	return cmds(init_list, sizeof(init_list));
}

void Tdl::DispSSD1306::refresh(const Rect *r)
{
	const uint8_t wr_cmd = SSD1306_CTRL_DATA;
	coord_t x0, y0, x1, y1;

	if (!m_pixbuf || !refresh_area(r, &x0, &y0, &x1, &y1))
		return;

	/*
	 * Unlike the SH1106, the SSD1306 has an horizontal addressing mode
	 * (which we selected in init()) where the RAM pointer wraps from the
	 * end of a page to the start of the next one, within a window that
	 * we set here: the columns and the pages (rows of 8 pixels) that
	 * the area covers. So no need to reposition the pointer for each
	 * page.
	 *
	 * We still send one page per transfer rather than the whole window
	 * at once, because the I2C backends double-buffer on the stack and
	 * stack is scarce on the Pico, and because a page's part of the
	 * window lies apart from the next one's in the buffer.
	 */
	uint8_t p0 = y0 >> 3, p1 = y1 >> 3;
	coord_t cols = x1 - x0 + 1;
	const uint8_t window[] = {
		SSD1306_COLUMNADDR,	(uint8_t)x0, (uint8_t)x1,
		SSD1306_PAGEADDR,	p0, p1,
	};
	if (cmds(window, sizeof(window)))
		return;

	for (unsigned int page = p0; page <= p1; page++) {
		if (m_i2c->cmd(&wr_cmd, 1, m_pixbuf + page * m_width + x0, cols) < 0)
			return;
	}
}
