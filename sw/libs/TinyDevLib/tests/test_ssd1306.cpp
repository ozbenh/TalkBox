/*
 * Host test of the SSD1306 driver against the simulated panel, and of
 * telling an SSD1306 from an SH1106
 */
#include <initializer_list>

#include "tdl_disp_SSD1306.h"
#include "tdl_disp_SH1106.h"
#include "tdl_i2c_detect.h"
#include "tdl_pen.h"

#include "check.h"
#include "fake_ssd1306.h"

using namespace Tdl;

/* contrast: the panel's default, the register value at level 255 */
static void run(DispSSD1306::geometry_t geo, int w, int h, int compins, int contrast)
{
	FakeSSD1306 hw;
	DispSSD1306 d(&hw, GPIOPin::INVALID(), geo);

	CHECK(d.get_width() == w && d.get_height() == h);
	CHECK(d.setup() == 0);
	CHECK(hw.on && hw.mode == 0 && hw.mux == h - 1);
	CHECK(hw.compins == compins && hw.pump == 0x14 && hw.contrast == contrast);
	CHECK(hw.unknown == 0);

	/* setup() must have wiped the visible RAM */
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			CHECK(hw.ram[y >> 3][x] == 0);

	/* A pattern through the public pixel API, with attempts outside */
	auto pat = [](int x, int y) { return ((x * 7 + y * 13 + (x ^ y)) % 5) == 0; };
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			d.set_pixel(x, y, pat(x, y));
	d.set_pixel(-1, 0, 1);
	d.set_pixel(w, 0, 1);
	d.set_pixel(0, -1, 1);
	d.set_pixel(0, h, 1);
	d.set_pixel(w - 1, h, 1);
	CHECK(d.get_pixel(0, h) == 0);

	/* Twice: the RAM pointer must come back to the origin */
	for (int rep = 0; rep < 2; rep++) {
		d.refresh();
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				CHECK(hw.pixel(x, y) == pat(x, y));
				CHECK(d.get_pixel(x, y) == (uint32_t)pat(x, y));
			}
	}

	/* Nothing written outside the panel area */
	for (int p = 0; p < 8; p++)
		for (int x = 0; x < 128; x++)
			if (p >= h / 8 || x >= w)
				CHECK(hw.ram[p][x] == 0xa5);

	/* draw_image from a mono pixmap, then clear */
	d.clear();
	Pixmap *pm = Pixmap::alloc(10, 6, fmt_mono);
	Pen *pen = pm->create_pen();
	pen->set_pixel(0, 0, 0xffffff);
	pen->set_pixel(9, 5, 0xffffff);
	d.draw_image(pm, 20, 9);
	d.refresh();
	CHECK(hw.pixel(20, 9) && hw.pixel(29, 14) && !hw.pixel(21, 9));
	CHECK(hw.ram[1][20] == 0x02 && hw.ram[1][29] == 0x40);
	delete pen;
	delete pm;

	d.clear();
	d.refresh();
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			CHECK(hw.ram[y >> 3][x] == 0);

	d.set_contrast(1);
	CHECK(hw.contrast == 1);
	d.set_contrast(255);
	CHECK(hw.contrast == contrast);
	d.set_invert(true);
	CHECK(hw.inv);
	d.set_invert(false);
	CHECK(!hw.inv);
	d.display_enable(false);
	CHECK(!hw.on);
	CHECK(hw.unknown == 0 && !hw.pending());

	printf("SSD1306 %dx%d: %d transfers, largest %d bytes\n", w, h, hw.xfers, hw.maxlen);
}

/* i2c_detect_display() on each kind of chip; then the driver it picks
 * sets the chip up as usual
 */
static void detect()
{
	{
		/* Nothing there */
		FakeSSD1306 hw;
		hw.nak = true;
		CHECK(i2c_detect_display(&hw) == I2C_DISPLAY_NONE);
	}
	for (bool status : { false, true }) {
		/* An SSD1306: reads not acknowledged, or answered with its
		 * status byte
		 */
		FakeSSD1306 hw;
		hw.status_reads = status;
		CHECK(i2c_detect_display(&hw) == I2C_DISPLAY_SSD1306);
		CHECK(hw.unknown == 0 && !hw.pending());
		DispSSD1306 d(&hw);
		CHECK(d.setup() == 0 && hw.unknown == 0 && !hw.pending());
	}
	for (bool dummy : { true, false }) {
		/* An SH1106, with or without a dummy byte before the data */
		FakeSSD1306 hw(true);
		hw.sh1106_dummy = dummy;
		CHECK(i2c_detect_display(&hw) == I2C_DISPLAY_SH1106);
		CHECK(hw.unknown == 0 && !hw.pending());
		DispSH1106 d(&hw);
		CHECK(d.setup() == 0 && hw.unknown == 0 && !hw.pending());
	}
	printf("detect: none, SSD1306 (2 kinds), SH1106 (2 kinds)\n");
}

/*
 * refresh() with a rectangle, on either driver: only the columns of the
 * pages (rows of 8 pixels) the rectangle covers reach the panel, clipped
 * to it, and nothing for a rectangle outside it. A whole refresh then
 * sends what was left out. On the SH1106, the 128 visible columns start
 * at RAM column 2.
 */
static void partial(bool sh1106)
{
	FakeSSD1306 hw(sh1106);
	Display *d = sh1106 ? (Display *)new DispSH1106(&hw) : new DispSSD1306(&hw);
	int off = sh1106 ? 2 : 0;
	int before;

	CHECK(d->setup() == 0);
	d->refresh();

	/* Columns 40 to 58, rows 3 to 15: pages 0 and 1, 19 columns each */
	d->set_pixel(40, 3, 1);
	d->set_pixel(58, 15, 1);
	d->set_pixel(100, 40, 1);
	before = hw.data_bytes;
	Rect r(40, 3, 19, 13);
	d->refresh(&r);
	CHECK(hw.data_bytes - before == 19 * 2);
	CHECK(hw.pixel(40 + off, 3) && hw.pixel(58 + off, 15));
	CHECK(!hw.pixel(100 + off, 40));
	CHECK(hw.ram[0][39 + off] == 0 && hw.ram[0][59 + off] == 0);

	/* Over the bottom right corner: clipped to columns 120 to 127 of
	 * page 7
	 */
	d->set_pixel(127, 63, 1);
	before = hw.data_bytes;
	Rect corner(120, 60, 20, 20);
	d->refresh(&corner);
	CHECK(hw.data_bytes - before == 8);
	CHECK(hw.pixel(127 + off, 63));

	/* Outside the panel: nothing sent */
	before = hw.xfers;
	Rect out(200, 0, 10, 10);
	d->refresh(&out);
	CHECK(hw.xfers == before);

	/* The whole frame: the pixel left out comes */
	d->refresh();
	CHECK(hw.pixel(100 + off, 40));
	CHECK(hw.unknown == 0 && !hw.pending());
	printf("%s: partial refresh\n", sh1106 ? "SH1106" : "SSD1306");
	delete d;
}

int main()
{
	partial(false);
	partial(true);

	detect();

	run(DispSSD1306::geo_128_64, 128, 64, 0x12, 0xCF);
	run(DispSSD1306::geo_128_32, 128, 32, 0x02, 0x8F);
	run(DispSSD1306::geo_96_16, 96, 16, 0x02, 0xAF);

	/* Absent display: setup() reports it and nothing blows up afterwards */
	{
		FakeSSD1306 dead;
		dead.nak = true;
		DispSSD1306 d(&dead);
		CHECK(d.setup() == ERR_IO);
		d.refresh();
		d.clear();
	}

	/* Never set up: destructor, refresh() and clear() must be safe */
	{
		FakeSSD1306 hw;
		DispSSD1306 d(&hw);
		d.refresh();
		d.clear();
		CHECK(hw.xfers == 0);
	}

	/* The contrast, on both drivers, with a panel maximum of 200: only
	 * kept before setup(), which sends it on the ramp (registers 1 to
	 * 200 in constant ratios of register + 3); sent at once after;
	 * 0 turns the panel off, above 0 on; a second setup() keeps the
	 * level
	 */
	for (bool sh1106 : { false, true }) {
		FakeSSD1306 hw(sh1106);
		Display *d = sh1106 ?
			(Display *)new DispSH1106(&hw, GPIOPin::INVALID(), DispSH1106::geo_128_64,
						  DispSH1106::vcc_switchcap, 200) :
			new DispSSD1306(&hw, GPIOPin::INVALID(), DispSSD1306::geo_128_64,
					DispSSD1306::vcc_switchcap, 200);

		d->set_contrast(200);
		CHECK(hw.xfers == 0);
		CHECK(d->setup() == 0 && hw.on && hw.contrast == 84);
		d->set_contrast(255);
		CHECK(hw.contrast == 200);
		d->set_contrast(0);
		CHECK(!hw.on && hw.contrast == 200);
		d->set_contrast(64);
		CHECK(hw.on && hw.contrast == 8);
		hw.contrast = 0;
		CHECK(d->setup() == 0 && hw.on && hw.contrast == 8);
		/* Set up at 0: the panel stays off */
		d->set_contrast(0);
		CHECK(d->setup() == 0 && !hw.on);
		CHECK(hw.unknown == 0 && !hw.pending());
		delete d;
	}

	/* setup() twice must not leak (valgrind checks that) */
	{
		FakeSSD1306 hw;
		DispSSD1306 d(&hw);
		CHECK(d.setup() == 0);
		CHECK(d.setup() == 0);
	}

	return test_result();
}
