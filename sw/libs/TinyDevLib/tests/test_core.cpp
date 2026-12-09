/*
 * Host tests of the core: blits and their clipping, pixel formats, the
 * pen's drawing, text, time stamps, the generic GPIO wrapper, and the
 * display drivers other than the SSD1306 (which has its own test).
 *
 * Most of these started as reproducers for bugs, so those blocks say
 * what used to go wrong.
 */
#include <cstdlib>
#include <thread>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

#include "tdl_image.h"
#include "tdl_pen.h"
#include "tdl_text.h"
#include "tdl_list.h"
#include "tdl_event.h"
#include "tdl_poll.h"
#include "tdl_list_page.h"
#include "tdl_event_gpio.h"
#include "tdl_shared_queue.h"
#include "tdl_async_event.h"
#include "tdl_shared_word.h"
#include "tdl_shared_fifo.h"
#include "tdl_disp_SSD1306.h"
#include "tdl_disp_SH1106.h"
#include "tdl_disp_SSD1351.h"
#include "tdl_disp_ILI9341.h"

#include "check.h"
#include "fake_ssd1306.h"
#include "fake_spi_display.h"

using namespace Tdl;

/* Value of the source pixel at (x, y), never 0 */
static uint32_t src_val(int x, int y) { return 1 + x + 8 * y; }

/*
 * Blits at offsets that hang off every edge. The cropping used to mix up
 * x and y, to write at the negative coordinates, and blend_image() used to
 * read the source from its origin whatever was cropped.
 */
static void test_blit_clipping()
{
	static const int offs[] = { -9, -8, -3, 0, 5, 12, 15, 16, 20 };
	Pixmap *src = Pixmap::alloc(8, 8, fmt_8bpp_gray);

	for (int y = 0; y < 8; y++)
		for (int x = 0; x < 8; x++)
			src->set_pixel(x, y, src_val(x, y));
	/* A hole, for blend_image() */
	src->set_pixel(4, 4, 0);

	for (int blend = 0; blend < 2; blend++)
	for (int ox : offs)
	for (int oy : offs) {
		Pixmap *dst = Pixmap::alloc(16, 16, fmt_8bpp_gray);

		for (int y = 0; y < 16; y++)
			for (int x = 0; x < 16; x++)
				dst->set_pixel(x, y, 0xee);
		if (blend)
			dst->blend_image(src, ox, oy);
		else
			dst->draw_image(src, ox, oy);

		int bad = 0;
		for (int y = 0; y < 16; y++)
			for (int x = 0; x < 16; x++) {
				int sx = x - ox, sy = y - oy;
				uint32_t want = 0xee;
				if (sx >= 0 && sx < 8 && sy >= 0 && sy < 8) {
					want = src->get_pixel(sx, sy);
					if (blend && want == 0)
						want = 0xee;
				}
				if (dst->get_pixel(x, y) != want)
					bad++;
			}
		if (bad)
			printf("  %s at (%d,%d): %d wrong pixels\n",
			       blend ? "blend" : "draw", ox, oy, bad);
		CHECK(bad == 0);
		delete dst;
	}
	delete src;
}

static int count_lit(const Image &img)
{
	int lit = 0;

	for (int y = 0; y < img.get_height(); y++)
		for (int x = 0; x < img.get_width(); x++)
			lit += img.get_pixel(x, y) != 0;
	return lit;
}

/* One line from (x1, y1), checked against the ideal one */
static void check_line(int n, int x1, int y1, int x2, int y2)
{
	Pixmap *pm = Pixmap::alloc(n, n, fmt_mono);
	Pen *pen = pm->create_pen(0xffffff, 3, 5);
	long dx = x2 - x1, dy = y2 - y1;
	long major = labs(dx) > labs(dy) ? labs(dx) : labs(dy);
	int bad = 0;

	pen->line(x1, y1, x2, y2);

	/* No lit pixel is more than half a pixel off the ideal line, or
	 * beyond its ends
	 */
	for (int y = 0; y < n; y++)
		for (int x = 0; x < n; x++) {
			if (!pm->get_pixel(x, y))
				continue;
			long d = (x - x1) * dy - (y - y1) * dx;
			if (2 * labs(d) > major)
				bad++;
			if ((x - x1) * (x - x2) > 0 || (y - y1) * (y - y2) > 0)
				bad++;
		}
	/* One pixel per step along the longer axis: no gap, no double.
	 * And line() leaves the cursor where it was
	 */
	bool ok = bad == 0 && count_lit(*pm) == major + 1 &&
		pm->get_pixel(x1, y1) && pm->get_pixel(x2, y2) &&
		pen->get_x() == 3 && pen->get_y() == 5;
	if (!ok)
		printf("  line (%d,%d)-(%d,%d): %d off, %d lit for %ld\n",
		       x1, y1, x2, y2, bad, count_lit(*pm), major + 1);
	CHECK(ok);
	delete pen;
	delete pm;
}

/* Lines, rectangles and fills drawn with a Pen */
static void test_pen()
{
	/* Lines from the centre to every point of the image: all slopes
	 * and directions, all lengths, including a single point
	 */
	for (int y = 0; y < 33; y++)
		for (int x = 0; x < 33; x++)
			check_line(33, 16, 16, x, y);
	check_line(33, 0, 0, 32, 32);
	check_line(33, 32, 3, 0, 29);

	Pixmap *pm = Pixmap::alloc(16, 16, fmt_mono);
	Pen *pen = pm->create_pen();

	/* Lines that leave the image are clipped */
	pen->line(-20, 5, 40, 9);
	CHECK(count_lit(*pm) == 16);
	pm->clear();
	pen->line(5, -10, 5, 30);
	CHECK(count_lit(*pm) == 16 && pm->get_pixel(5, 0) && pm->get_pixel(5, 15));
	pm->clear();
	pen->line(30, 7, -30, 7);
	CHECK(count_lit(*pm) == 16 && pen->get_x() == 0 && pen->get_y() == 0);
	pm->clear();
	pen->line(0, 16, 15, 16);
	pen->line(-5, -5, -1, -1);
	pen->line(16, 0, 16, 15);
	pen->line(-3, 20, 40, 30);
	CHECK(count_lit(*pm) == 0);

	pen->moveto(5, 6);
	pen->move_by(-3, -4);
	CHECK(pen->get_x() == 2 && pen->get_y() == 2);
	pen->move_by(0, 0);
	CHECK(pen->get_x() == 2 && pen->get_y() == 2);

	/* line_to() does move the cursor, and so carries on from the last one */
	pen->line_to(10, 2);
	pen->line_to(10, 8);
	pen->line_to(2, 2);
	CHECK(pen->get_x() == 2 && pen->get_y() == 2);
	CHECK(pm->get_pixel(2, 2) && pm->get_pixel(10, 2) && pm->get_pixel(10, 8));
	CHECK(pm->get_pixel(6, 2) && pm->get_pixel(10, 5) && pm->get_pixel(6, 5));
	CHECK(!pm->get_pixel(3, 8) && !pm->get_pixel(11, 2));
	/* 9 + 6 more + 7 more: the corners are shared */
	CHECK(count_lit(*pm) == 22);

	/* Outline */
	pm->clear();
	pen->moveto(1, 1);
	pen->rect(3, 4, 6, 5);
	CHECK(count_lit(*pm) == 2 * 6 + 2 * 5 - 4);
	CHECK(pm->get_pixel(3, 4) && pm->get_pixel(8, 4) && pm->get_pixel(3, 8) && pm->get_pixel(8, 8));
	CHECK(!pm->get_pixel(4, 5) && !pm->get_pixel(7, 7));
	CHECK(!pm->get_pixel(9, 4) && !pm->get_pixel(2, 4) && !pm->get_pixel(3, 9) && !pm->get_pixel(3, 3));
	CHECK(pen->get_x() == 1 && pen->get_y() == 1);

	/* Degenerate sizes */
	static const struct { int w, h, lit; } sizes[] = {
		{ 1, 1, 1 }, { 5, 1, 5 }, { 1, 5, 5 }, { 2, 2, 4 }, { 3, 2, 6 }, { 2, 3, 6 },
		{ 3, 3, 8 }, { 0, 5, 0 }, { 5, 0, 0 }, { -3, 4, 0 }, { 4, -3, 0 },
	};
	for (const auto &s : sizes) {
		pm->clear();
		pen->rect(4, 4, s.w, s.h);
		CHECK(count_lit(*pm) == s.lit);
		pm->clear();
		pen->fill_rect(4, 4, s.w, s.h);
		CHECK(count_lit(*pm) == (s.w > 0 && s.h > 0 ? s.w * s.h : 0));
	}

	/* Filled */
	pm->clear();
	pen->fill_rect(3, 4, 6, 5);
	CHECK(count_lit(*pm) == 30 && pm->get_pixel(3, 4) && pm->get_pixel(8, 8) && pm->get_pixel(5, 6));
	CHECK(!pm->get_pixel(9, 8) && !pm->get_pixel(8, 9) && !pm->get_pixel(2, 4) && !pm->get_pixel(3, 3));
	CHECK(pen->get_x() == 1 && pen->get_y() == 1);
	pm->clear();
	/* The xxx_to() ones go from the cursor to the destination, both
	 * included, and leave the cursor there
	 */
	pen->moveto(3, 4);
	pen->fill_rect_to(8, 8);
	CHECK(count_lit(*pm) == 30 && pm->get_pixel(3, 4) && pm->get_pixel(8, 8) && !pm->get_pixel(9, 9));
	CHECK(pen->get_x() == 8 && pen->get_y() == 8);
	pm->clear();
	pen->moveto(3, 4);
	pen->rect_to(8, 8);
	CHECK(count_lit(*pm) == 18 && pm->get_pixel(8, 8) && !pm->get_pixel(5, 6));
	CHECK(pen->get_x() == 8 && pen->get_y() == 8);
	/* So a line can carry on from the corner */
	pen->line_to(15, 8);
	CHECK(count_lit(*pm) == 18 + 7 && pen->get_x() == 15 && pen->get_y() == 8);
	/* The destination can be in any direction from the cursor */
	pm->clear();
	pen->moveto(8, 8);
	pen->fill_rect_to(3, 4);
	CHECK(count_lit(*pm) == 30 && pm->get_pixel(3, 4) && pm->get_pixel(8, 8) && !pm->get_pixel(2, 4));
	CHECK(pen->get_x() == 3 && pen->get_y() == 4);
	pm->clear();
	pen->moveto(8, 4);
	pen->rect_to(3, 8);
	CHECK(count_lit(*pm) == 18 && pm->get_pixel(3, 4) && pm->get_pixel(8, 8) && !pm->get_pixel(5, 6));
	CHECK(pen->get_x() == 3 && pen->get_y() == 8);
	/* To where the cursor already is: one pixel */
	pm->clear();
	pen->rect_to(3, 8);
	pen->fill_rect_to(3, 8);
	CHECK(count_lit(*pm) == 1 && pm->get_pixel(3, 8) && pen->get_x() == 3 && pen->get_y() == 8);
	/* To outside the image: clipped, and the cursor still goes there */
	pm->clear();
	pen->moveto(14, 14);
	pen->fill_rect_to(30, 20);
	CHECK(count_lit(*pm) == 4 && pen->get_x() == 30 && pen->get_y() == 20);

	/* The xxx_by() ones take a size instead of a destination */
	pm->clear();
	pen->moveto(3, 4);
	pen->fill_rect_by(6, 5);
	CHECK(count_lit(*pm) == 30 && pm->get_pixel(3, 4) && pm->get_pixel(8, 8) && !pm->get_pixel(9, 9));
	CHECK(pen->get_x() == 8 && pen->get_y() == 8);
	pm->clear();
	pen->moveto(3, 4);
	pen->rect_by(6, 5);
	CHECK(count_lit(*pm) == 18 && pm->get_pixel(8, 8) && !pm->get_pixel(5, 6));
	CHECK(pen->get_x() == 8 && pen->get_y() == 8);
	pen->rect_by(1, 1);
	pen->rect_by(0, 4);
	pen->fill_rect_by(4, -1);
	CHECK(count_lit(*pm) == 18 && pen->get_x() == 8 && pen->get_y() == 8);

	/* Rectangles that leave the image are clipped */
	pm->clear();
	pen->fill_rect(-2, -2, 5, 5);
	CHECK(count_lit(*pm) == 9 && pm->get_pixel(2, 2) && !pm->get_pixel(3, 3));
	pm->clear();
	pen->rect(-2, -2, 5, 5);
	CHECK(count_lit(*pm) == 5 && pm->get_pixel(0, 2) && pm->get_pixel(2, 0) && !pm->get_pixel(0, 0));
	pm->clear();
	pen->fill_rect(14, 14, 10, 10);
	CHECK(count_lit(*pm) == 4);
	pen->rect(-5, -5, 100, 100);
	pen->fill_rect(100, 100, 5, 5);
	pen->fill_rect(-10, 3, 5, 5);
	CHECK(count_lit(*pm) == 4);
	pen->fill_rect(-100, -100, 1000, 1000);
	CHECK(count_lit(*pm) == 256);

	/* Drawing in black erases */
	pen->set_colour(0);
	pen->fill_rect(4, 4, 8, 8);
	CHECK(count_lit(*pm) == 256 - 64 && !pm->get_pixel(4, 4) && pm->get_pixel(3, 3));
	delete pen;
	delete pm;

	/* Other formats: the pen's colour is converted */
	static const struct { image_format_t fmt; uint32_t start, grey; } fmts[] = {
		{ fmt_4bpp_gray, 0x3,      0x8 },
		{ fmt_8bpp_gray, 0x12,     0x80 },
		{ fmt_16bpp,     0x1234,   0x8410 },
		{ fmt_32bpp,     0x123456, 0x808080 },
	};
	for (const auto &f : fmts) {
		Pixmap *p = Pixmap::alloc(5, 5, f.fmt);
		Pen *n = p->create_pen(0x808080);

		p->set_pixel(1, 1, f.start);
		p->set_pixel(4, 4, f.start);
		n->line(0, 2, 4, 2);
		n->fill_rect(3, 3, 1, 1);
		CHECK(p->get_pixel(0, 2) == f.grey && p->get_pixel(4, 2) == f.grey);
		CHECK(p->get_pixel(3, 3) == f.grey && p->get_pixel(4, 4) == f.start);
		CHECK(p->get_pixel(1, 1) == f.start);
		delete n;
		delete p;
	}

	/* On a buffered display, through to the panel */
	{
		FakeSSD1306 hw;
		DispSSD1306 d(&hw);
		CHECK(d.setup() == 0);
		Pen *n = d.create_pen();

		n->rect(0, 0, 128, 64);
		n->line(1, 1, 126, 62);
		n->moveto(100, 10);
		n->fill_rect_to(109, 19);
		d.refresh();
		CHECK(hw.pixel(0, 0) && hw.pixel(127, 63) && hw.pixel(127, 0) && hw.pixel(0, 63));
		CHECK(hw.pixel(1, 1) && hw.pixel(126, 62) && !hw.pixel(1, 2));
		CHECK(hw.pixel(109, 19) && !hw.pixel(110, 20) && hw.pixel(100, 10) && !hw.pixel(99, 10));
		delete n;
	}

	/* On an unbuffered one */
	{
		FakeSSD1351 hw;
		DispSSD1351 d(&hw, FakePin(&hw.dc));
		CHECK(d.setup() == 0);
		Pen *n = d.create_pen(0xff0000);

		n->line(0, 10, 127, 10);
		n->line(3, 0, 60, 127);
		n->fill_rect(120, 120, 20, 20);
		n->rect(10, 20, 4, 4);
		CHECK(hw.ram[10][0] == 0xf800 && hw.ram[10][127] == 0xf800 && hw.ram[11][0] == 0);
		CHECK(hw.ram[0][3] == 0xf800 && hw.ram[127][60] == 0xf800);
		CHECK(hw.ram[127][127] == 0xf800 && hw.ram[119][119] == 0 && hw.ram[120][120] == 0xf800);
		CHECK(hw.ram[20][10] == 0xf800 && hw.ram[23][13] == 0xf800 && hw.ram[21][11] == 0);
		CHECK(hw.bad == 0 && hw.selected == 0);
		delete n;
	}

	/* A Texter is a Pen */
	{
		Pixmap *p = Pixmap::alloc(8, 8, fmt_mono);
		Texter t(p, nullptr, 0xffffff, 1, 6);

		t.line_to(6, 6);
		t.rect(0, 0, 8, 8);
		CHECK(count_lit(*p) == 28 + 6 && t.get_x() == 6);
		delete p;
	}
}

/*
 * 4bpp pixmaps shifted by 1 bit where a nibble was meant, and the 16bpp to
 * 32bpp conversion filled the low green bits from the wrong end.
 */
static void test_formats()
{
	static const uint8_t vals[] = { 0xa, 0x5, 0xf, 0x1, 0x0, 0x8, 0x3, 0xc };
	Pixmap *p = Pixmap::alloc(4, 2, fmt_4bpp_gray);

	for (int i = 0; i < 8; i++)
		p->set_pixel(i & 3, i >> 2, vals[i]);
	for (int i = 0; i < 8; i++)
		CHECK(p->get_pixel(i & 3, i >> 2) == vals[i]);
	/* Overwrite one, the neighbours must not move */
	p->set_pixel(1, 0, 0x0);
	CHECK(p->get_pixel(0, 0) == 0xa && p->get_pixel(1, 0) == 0x0 && p->get_pixel(2, 0) == 0xf);
	delete p;

	CHECK(Image::conv_pixel(0xffff, fmt_16bpp, fmt_32bpp) == 0xffffff);
	CHECK(Image::conv_pixel(0x07e0, fmt_16bpp, fmt_32bpp) == 0x00ff00);
	CHECK(Image::conv_pixel(0x0400, fmt_16bpp, fmt_32bpp) == 0x008200);
	CHECK(Image::conv_pixel(0x0020, fmt_16bpp, fmt_32bpp) == 0x000400);
	CHECK(Image::conv_pixel(0xf800, fmt_16bpp, fmt_32bpp) == 0xff0000);
	CHECK(Image::conv_pixel(0x001f, fmt_16bpp, fmt_32bpp) == 0x0000ff);
	CHECK(Image::conv_pixel(0xffffff, fmt_32bpp, fmt_16bpp) == 0xffff);
}

/*
 * Text through an Adafruit font. The pixel accessors of the pixmap types
 * were only known to tdl_image.cpp; any other file using a pixmap type
 * (tdl_text.cpp does) got do-nothing ones, and the linker kept whichever
 * came first. With tdl_text.o linked before tdl_image.o, as the Makefile
 * does on purpose, glyphs read as blank.
 */
static void test_text()
{
	/* One glyph, 'A': 3x2 pixels, "X.X" over ".X.", sitting on the baseline */
	static uint8_t bitmap[] = { 0xa8 };
	static GFXglyph glyphs[] = { { 0, 3, 2, 4, 0, -2 } };
	static const GFXfont gfx = { bitmap, glyphs, 'A', 'A', 8 };

	AdafruitFont font(&gfx);
	Pixmap *dst = Pixmap::alloc(16, 8, fmt_mono);
	Texter t(dst, &font, 0xffffff, 2, 5);

	t.write("AzA");	/* 'z' is not in the font and is skipped */

	int lit = 0;
	for (int y = 0; y < 8; y++)
		for (int x = 0; x < 16; x++)
			lit += dst->get_pixel(x, y);
	CHECK(lit == 6);
	CHECK(dst->get_pixel(2, 3) && !dst->get_pixel(3, 3) && dst->get_pixel(4, 3));
	CHECK(!dst->get_pixel(2, 4) && dst->get_pixel(3, 4) && !dst->get_pixel(4, 4));
	CHECK(dst->get_pixel(6, 3) && dst->get_pixel(7, 4) && dst->get_pixel(8, 3));
	CHECK(t.get_x() == 10);
	delete dst;

	/* Inverted: the cell (4 wide, ascent 2 above the cursor down to the
	 * descent of 6 below) white, the glyph black
	 */
	dst = Pixmap::alloc(16, 12, fmt_mono);
	Texter ti(dst, &font, 0xffffff, 2, 5);
	ti.set_invert(true);
	ti.write("A");
	lit = 0;
	for (int y = 0; y < 12; y++)
		for (int x = 0; x < 16; x++)
			lit += dst->get_pixel(x, y);
	CHECK(lit == 4 * 8 - 3);
	CHECK(!dst->get_pixel(2, 3) && dst->get_pixel(3, 3) && !dst->get_pixel(4, 3));
	CHECK(dst->get_pixel(2, 4) && !dst->get_pixel(3, 4) && dst->get_pixel(4, 4));
	CHECK(dst->get_pixel(5, 3) && dst->get_pixel(5, 10));
	CHECK(!dst->get_pixel(1, 3) && !dst->get_pixel(6, 3));
	CHECK(!dst->get_pixel(2, 2) && !dst->get_pixel(2, 11));
	CHECK(ti.get_x() == 6);
	delete dst;
}

/*
 * The intrusive list: order, removal (also during iteration), an object
 * leaving its list when destroyed or added to another, and an object on
 * two kinds of lists at once
 */
struct ByB {};
struct Item : public ListNode<Item>, public ListNode<Item, ByB> {
	int v;
	Item(int v) : v(v) { }
};

static int list_values(List<Item> &l)
{
	int r = 0;
	for (Item &i : l)
		r = r * 10 + i.v;
	return r;
}

static void test_list()
{
	List<Item> l, l2;
	Item a(1), b(2), c(3);

	CHECK(l.empty() && l.size() == 0 && !l.head() && !l.tail());
	l.add_tail(&b);
	l.add_tail(&c);
	l.add_head(&a);
	CHECK(list_values(l) == 123 && l.size() == 3);
	CHECK(l.head() == &a && l.tail() == &c);
	CHECK(l.next(&a) == &b && l.next(&b) == &c && !l.next(&c));
	CHECK(l.prev(&c) == &b && l.prev(&b) == &a && !l.prev(&a));
	CHECK(l.is_head(&a) && !l.is_head(&b) && l.is_tail(&c) && !l.is_tail(&b));

	CHECK(l.remove(&b) == &b);
	CHECK(list_values(l) == 13 && !Tdl::linked(&b));
	CHECK(!l.remove(&b));	/* not on a list: nothing happens */
	CHECK(list_values(l) == 13);

	/* To another list */
	l.remove(&a);
	l2.add_tail(&a);
	CHECK(list_values(l) == 3 && list_values(l2) == 1);

	/* Removing the current object while iterating */
	l2.remove(&a);
	l.add_tail(&a);
	l.add_tail(&b);
	for (Item &i : l)
		if (i.v != 2)
			l.remove(&i);
	CHECK(list_values(l) == 2);

	/* Destroyed while on the list */
	{
		Item d(4);
		l.add_tail(&d);
		CHECK(list_values(l) == 24);
	}
	CHECK(list_values(l) == 2);

	/* On two kinds of lists */
	List<Item, ByB> lb;
	lb.add_tail(&c);
	lb.add_tail(&b);
	CHECK(list_values(l) == 2 && lb.size() == 2 && lb.head() == &c);
	lb.remove(&b);
	CHECK(list_values(l) == 2 && lb.size() == 1);

	/* The short spelling, one kind of list at a time */
	CHECK(Tdl::linked<ByB>(&c) && !Tdl::linked(&c));
	lb.add_tail(&b);
	Tdl::unlink<ByB>(&c);
	CHECK(!Tdl::linked<ByB>(&c) && lb.size() == 1 && lb.head() == &b);
	CHECK(Tdl::linked(&b));
	Tdl::unlink(&b);
	CHECK(!Tdl::linked(&b) && Tdl::linked<ByB>(&b) && l.empty());
	lb.remove(&b);
	l.add_tail(&b);

	/* A copy isn't on any list */
	Item e(b);
	CHECK(!Tdl::linked(&e) && l.size() == 1);

	/* A stack: push() and pop() at the head */
	List<Item> q;
	q.push(&a);
	q.push(&e);
	CHECK(list_values(q) == 21);
	CHECK(q.pop() == &e && q.remove_head() == &a && !q.pop() && q.empty());

	/* With TDL_DEBUG, adding an object that is already on a list aborts */
	q.add_tail(&a);
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		l.add_tail(&a);
		_exit(0);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

/*
 * Events: an emitter calls its target, a receiver passes what it doesn't
 * handle up, and (with TDL_DEBUG) a receiver destroyed while an emitter
 * still targets it aborts
 */
struct Recv : public EventReceiver {
	uint32_t handles;	/* the one type it handles */
	uint32_t last = 0;
	int count = 0;
	Recv(uint32_t handles, EventReceiver *up = nullptr)
		: EventReceiver(up), handles(handles) { }
	bool event(const event_t &ev) override
	{
		if (ev.type != handles)
			return pass_up(ev);
		last = ev.type;
		count++;
		return true;
	}
};

static void test_event()
{
	Recv app(2), page(1, &app);
	EventEmitter e(&page), none;
	int data;

	CHECK(e.emit(1) && page.count == 1 && app.count == 0);
	CHECK(e.emit(2, &data) && page.count == 1 && app.count == 1);
	CHECK(!e.emit(3) && page.count == 1 && app.count == 1);
	CHECK(!none.emit(1));
	CHECK(e.target() == &page && page.up() == &app);

	/* Retargeted, then destroyed with nothing targeting it: fine */
	{
		Recv tmp(5);
		e.set_target(&tmp);
		CHECK(e.emit(5) && tmp.count == 1);
		e.set_target(&page);
	}

	/* Destroyed while still a target */
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		Recv *r = new Recv(1);
		EventEmitter stale(r);
		delete r;
		_exit(0);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

/* A poller that records its turn, and can destroy a poller or attach one */
struct TestPoller : public Poller {
	int id;
	char *log;
	TestPoller *kill = nullptr;
	TestPoller *add = nullptr;
	PollLoop *loop = nullptr;

	TestPoller(int id, char *log) : id(id), log(log) { }
	void poll() override
	{
		size_t n = strlen(log);
		log[n] = '0' + id;
		log[n + 1] = 0;
		if (kill) {
			TestPoller *k = kill;
			kill = nullptr;
			delete k;
			/* Destroyed itself: touch nothing more */
			if (k == this)
				return;
		}
		if (add) {
			add->attach(loop);
			add = nullptr;
		}
	}
};

/*
 * Poll loops: order, the default loop, and pollers destroyed (the next
 * one, or the current one) or attached while the loop runs
 */
static void test_poll()
{
	char log[64] = "";
	PollLoop loop;
	TestPoller *a = new TestPoller(1, log);
	TestPoller *b = new TestPoller(2, log);
	TestPoller *c = new TestPoller(3, log);

	CHECK(PollLoop::Default() == &loop);
	a->attach();
	b->attach(&loop);
	c->attach();
	loop.poll();
	CHECK(!strcmp(log, "123"));

	/* a destroys b, the next one: c is still polled */
	a->kill = b;
	log[0] = 0;
	loop.poll();
	CHECK(!strcmp(log, "13"));

	/* c destroys itself, the last one */
	c->kill = c;
	log[0] = 0;
	loop.poll();
	CHECK(!strcmp(log, "13"));
	log[0] = 0;
	loop.poll();
	CHECK(!strcmp(log, "1"));

	/* Attached during a pass by the last poller: polled from the next
	 * pass
	 */
	TestPoller *d = new TestPoller(4, log);
	a->add = d;
	a->loop = &loop;
	log[0] = 0;
	loop.poll();
	CHECK(!strcmp(log, "1"));
	log[0] = 0;
	loop.poll();
	CHECK(!strcmp(log, "14"));

	/* Detached: no longer polled */
	a->detach();
	log[0] = 0;
	loop.poll();
	CHECK(!strcmp(log, "4"));
	delete a;

	/* Attaching twice is a bug */
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		d->attach(&loop);
		_exit(0);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);

	delete d;
}

/* A display that is only a pixmap, for the pages */
struct PixmapDisplay : public Display {
	Pixmap *fb;
	int refreshes = 0;

	PixmapDisplay(coord_t w, coord_t h)
		: Display(w, h, fmt_mono, flag_can_read | flag_buffered_display),
		  fb(Pixmap::alloc(w, h, fmt_mono)) { }
	~PixmapDisplay() { delete fb; }
	bool enabled = true;
	int contrast = -1;

	int setup(bool) override { return 0; }
	/* The last refresh's area: the whole display for none */
	int area_x = -1, area_y = -1, area_w = -1, area_h = -1;

	void refresh(const Rect *r = nullptr) override
	{
		refreshes++;
		area_x = r ? r->m_top_left.x : 0;
		area_y = r ? r->m_top_left.y : 0;
		area_w = r ? r->m_bot_right.x - area_x : get_width();
		area_h = r ? r->m_bot_right.y - area_y : get_height();
	}
	void display_enable(bool enable) override { enabled = enable; }
	/* As Display says: 0 off, above 0 on */
	void set_contrast(uint8_t level) override { contrast = level; enabled = level; }
protected:
	void __set_pixel(coord_t x, coord_t y, uint32_t p) override { fb->set_pixel(x, y, p); }
	uint32_t __get_pixel(coord_t x, coord_t y) const override { return fb->get_pixel(x, y); }
};

struct TestMenu : public ListPage {
	const char *items[5] = { "AA", "A", "AAA", "A", "AA" };
	int chosen = -1;
	bool *deleted;

	TestMenu(Font *f, bool *deleted) : ListPage(f, f), deleted(deleted) { }
	~TestMenu() { *deleted = true; }
	const char *title() override { return "A\nAA"; }
	unsigned int item_count() override { return 5; }
	const char *item(unsigned int i) override { return items[i]; }
	void selected(unsigned int i) override { chosen = i; }
	/* Stays when the display is blanked, unless told to go back */
	bool back_on_blank = false;
	void blanked() override { if (back_on_blank) ListPage::blanked(); }
	using ListPage::selection;
};

/*
 * The page stack's contrasts: 255 and 0 by default, set at once as the
 * display is, and on each blank and unblank
 */
struct BlankPage : public Page {
	void draw() override { }
};

static void test_page_contrast()
{
	PixmapDisplay d(32, 40);
	PageStack stack(&d, 0);
	BlankPage *p = new BlankPage;

	p->push(&stack);
	stack.blank();
	CHECK(d.contrast == 0 && !d.enabled);
	stack.unblank();
	CHECK(d.contrast == 255 && d.enabled);

	stack.set_contrast(100, 10);
	CHECK(d.contrast == 100);
	stack.blank();
	CHECK(d.contrast == 10);
	stack.set_contrast(120, 0);
	CHECK(d.contrast == 0);
	stack.unblank();
	CHECK(d.contrast == 120);
	p->pop();
}

/*
 * A list page: moving the selection, scrolling, selecting, going back.
 * The font has lines of 8 (ascent 2, descent 6), so rows of 9 with
 * their margin above: on a display 40 high, the two title lines and the
 * rule leave room for two items.
 */
static void test_list_page()
{
	static uint8_t bitmap[] = { 0xa8 };
	static GFXglyph glyphs[] = { { 0, 3, 2, 4, 0, -2 } };
	static const GFXfont gfx = { bitmap, glyphs, 'A', 'A', 8 };
	AdafruitFont font(&gfx);
	PixmapDisplay d(32, 40);
	PageStack stack(&d, 0);
	bool deleted = false;
	TestMenu *m = new TestMenu(&font, &deleted);

	ListPage::set_events(1, 2, 3, 4);
	m->push(&stack);
	CHECK(m->selection() == 0 && d.refreshes == 1);
	/* The rule under the title, the first item's row inverted, margin
	 * included: rows 18 to 26, and column 0 to the left of the text
	 */
	CHECK(d.get_pixel(10, 16) && !d.get_pixel(10, 17));
	CHECK(d.get_pixel(31, 18) && d.get_pixel(31, 26) && !d.get_pixel(31, 27));
	CHECK(d.get_pixel(0, 18) && d.get_pixel(0, 26));
	/* The first 'A' of "AA" starts a pixel in, at column 1. The cursor
	 * is at 21 (row 18, margin 1, ascent 2) and the glyph's rows at 19
	 * and 20: "X.X" over ".X.", in black on white
	 */
	CHECK(!d.get_pixel(1, 19) && d.get_pixel(2, 19) && !d.get_pixel(3, 19));
	CHECK(d.get_pixel(1, 20) && !d.get_pixel(2, 20) && d.get_pixel(3, 20));
	/* More below: a triangle pointing down at the right of the second
	 * row (rows 27 to 35), 5 wide and 3 high from row 30, centred on
	 * column 28. Nothing above: no triangle in the first row.
	 */
	CHECK(d.get_pixel(26, 30) && d.get_pixel(30, 30) && !d.get_pixel(25, 30));
	CHECK(!d.get_pixel(26, 32) && d.get_pixel(28, 32));
	CHECK(d.get_pixel(28, 21) && d.get_pixel(26, 23));

	CHECK(stack.event(event_t { 1, nullptr }) && m->selection() == 0);
	stack.event(event_t { 2, nullptr });
	stack.event(event_t { 2, nullptr });
	stack.event(event_t { 2, nullptr });
	CHECK(m->selection() == 3);
	/* Scrolled: items 2 and 3 shown, 3 inverted in the second row */
	CHECK(!d.get_pixel(31, 18) && d.get_pixel(31, 27) && d.get_pixel(31, 35) &&
	      !d.get_pixel(31, 36));
	/* More above, pointing up in the first row; more below, in black
	 * on the selected second row
	 */
	CHECK(d.get_pixel(28, 21) && !d.get_pixel(27, 21) && d.get_pixel(26, 23));
	CHECK(!d.get_pixel(26, 30) && !d.get_pixel(28, 32) && d.get_pixel(25, 30));
	stack.event(event_t { 2, nullptr });
	stack.event(event_t { 2, nullptr });
	CHECK(m->selection() == 4);
	/* At the end: nothing below any more */
	CHECK(d.get_pixel(28, 21) && d.get_pixel(26, 31) && d.get_pixel(28, 33));

	CHECK(stack.event(event_t { 3, nullptr }) && m->chosen == 4);

	/* The key that wakes a blanked display does nothing else */
	stack.set_autoblank(10);
	stack.blank();
	CHECK(stack.event(event_t { 1, nullptr }) && m->selection() == 4);
	CHECK(stack.event(event_t { 1, nullptr }) && m->selection() == 3);
	stack.set_autoblank(0);
	/* Not one of the list's events, and nothing up */
	CHECK(!stack.event(event_t { 9, nullptr }));

	/* Back pops the page, and deletes it */
	CHECK(stack.event(event_t { 4, nullptr }) && deleted);
	CHECK(!stack.event(event_t { 2, nullptr }));

	/* So does the display being blanked */
	deleted = false;
	m = new TestMenu(&font, &deleted);
	m->back_on_blank = true;
	m->push(&stack);
	stack.blank();
	CHECK(deleted);
	stack.unblank();

	/* But not while covered by a page that stays: it goes back once
	 * on top again
	 */
	bool top_deleted = false;
	TestMenu *top = new TestMenu(&font, &top_deleted);
	deleted = false;
	m = new TestMenu(&font, &deleted);
	m->back_on_blank = true;
	m->push(&stack);
	top->push(&stack);
	stack.blank();
	CHECK(!deleted && !top_deleted);
	stack.unblank();
	top->pop();
	CHECK(top_deleted);
	stack.blank();
	CHECK(deleted);
	stack.unblank();
	ListPage::set_events(0, 0, 0, 0);
}

struct SubMenu : public ListPage {
	const char *ttl, *sub;

	SubMenu(Font *tf, Font *f, const char *ttl, const char *sub)
		: ListPage(tf, f), ttl(ttl), sub(sub) { }
	const char *title() override { return ttl; }
	const char *subtitle() override { return sub; }
	unsigned int item_count() override { return 1; }
	const char *item(unsigned int i) override { return "A"; }
	void selected(unsigned int i) override { }
};

/*
 * The subtitle: in the item font, under the title, above the rule. The
 * title font has lines of 8 (ascent 2), the item font lines of 6 (ascent
 * 2), and "A" is "X.X" over ".X." in its first 3 columns.
 */
static void test_list_page_subtitle()
{
	static uint8_t bitmap[] = { 0xa8 };
	static GFXglyph glyphs[] = { { 0, 3, 2, 4, 0, -2 } };
	static const GFXfont gfx_title = { bitmap, glyphs, 'A', 'A', 8 };
	static const GFXfont gfx_item = { bitmap, glyphs, 'A', 'A', 6 };
	AdafruitFont title_font(&gfx_title), item_font(&gfx_item);
	PixmapDisplay d(32, 40);
	PageStack stack(&d, 0);
	SubMenu *m;

	/* Title and subtitle: the subtitle's glyph in rows 8 and 9, the
	 * rule at 8 + 6
	 */
	m = new SubMenu(&title_font, &item_font, "A", "A");
	m->push(&stack);
	CHECK(d.get_pixel(0, 8) && !d.get_pixel(1, 8) && d.get_pixel(2, 8));
	CHECK(!d.get_pixel(0, 9) && d.get_pixel(1, 9));
	CHECK(d.get_pixel(10, 14) && !d.get_pixel(10, 13) && !d.get_pixel(10, 8));
	m->pop();

	/* No subtitle: the rule right under the title, the row under it
	 * empty
	 */
	m = new SubMenu(&title_font, &item_font, "A", nullptr);
	m->push(&stack);
	CHECK(d.get_pixel(10, 8) && !d.get_pixel(10, 9));
	m->pop();

	/* Only a subtitle: at the top, the rule under it */
	m = new SubMenu(&title_font, &item_font, "", "A");
	m->push(&stack);
	CHECK(d.get_pixel(0, 0) && d.get_pixel(1, 1) && d.get_pixel(10, 6));
	m->pop();
}

/*
 * The last row may lose its bottom margin: on a display 37 high, the
 * title "A\nAA" (rows of 8, rule at 16) leaves 19 for rows of 9, so
 * two rows, the second from 27 to 35 with its text in rows 28 and 29
 */
static void test_list_page_last_row()
{
	static uint8_t bitmap[] = { 0xa8 };
	static GFXglyph glyphs[] = { { 0, 3, 2, 4, 0, -2 } };
	static const GFXfont gfx = { bitmap, glyphs, 'A', 'A', 8 };
	AdafruitFont font(&gfx);
	PixmapDisplay d(32, 37);
	PageStack stack(&d, 0);
	bool deleted = false;
	TestMenu *m = new TestMenu(&font, &deleted);

	m->push(&stack);
	CHECK(d.get_pixel(1, 28) && !d.get_pixel(2, 28) && d.get_pixel(3, 28));
	CHECK(!d.get_pixel(1, 29) && d.get_pixel(2, 29));
	m->pop();
	CHECK(deleted);
}

/*
 * Screen dim: the autoblank time dims the display and keeps the page
 * drawn, and the key that ends the dim acts on the page too. The key that
 * ends a blank still does nothing else.
 */
static void test_list_page_dim()
{
	static uint8_t bitmap[] = { 0xa8 };
	static GFXglyph glyphs[] = { { 0, 3, 2, 4, 0, -2 } };
	static const GFXfont gfx = { bitmap, glyphs, 'A', 'A', 8 };
	AdafruitFont font(&gfx);
	PixmapDisplay d(32, 40);
	PageStack stack(&d, 0);
	bool deleted = false;
	TestMenu *m = new TestMenu(&font, &deleted);

	ListPage::set_events(1, 2, 3, 4);
	m->push(&stack);
	stack.set_autodim(true);
	stack.set_autoblank(1);
	sleep_ms(1100);
	stack.poll();
	CHECK(d.contrast == 0 && !deleted);
	CHECK(stack.event(event_t { 2, nullptr }) && m->selection() == 1 && d.contrast == 255);

	stack.blank();
	CHECK(stack.event(event_t { 2, nullptr }) && m->selection() == 1 && d.contrast == 255);
	stack.set_autoblank(0);
	m->pop();
	CHECK(deleted);
	ListPage::set_events(0, 0, 0, 0);
}

/* Its first item, 40 pixels wide, is too wide for its row */
struct LongMenu : public ListPage {
	const char *items[3] = { "AAAAAAAAAA", "A", "AAAAAAAAAA" };

	LongMenu(Font *f) : ListPage(f, f) { }
	const char *title() override { return "A\nAA"; }
	unsigned int item_count() override { return 3; }
	const char *item(unsigned int i) override { return items[i]; }
	using ListPage::selection;
};

/* Whether row 19, the selected first row's top line of text, shows
 * "AAAA..." from column start, scrolled shift pixels left, in black on
 * white, for columns start to last
 */
static bool row_shows(PixmapDisplay &d, coord_t start, coord_t shift, coord_t last)
{
	for (coord_t x = start; x <= last; x++) {
		coord_t p = x - start + shift;
		bool ink = p % 4 == 0 || p % 4 == 2;

		if (d.get_pixel(x, 19) == ink)
			return false;
	}
	return true;
}

/* Sleep ms, then run one pass of the stack */
static void poll_after(PageStack &stack, int ms)
{
	sleep_ms(ms);
	stack.poll();
}

/*
 * The selected item's text scrolls left when too wide: on a display 32
 * wide, the text has columns 1 to 30, so "AAAAAAAAAA" scrolls by 10. It
 * waits a second, moves 2 pixels every 80 ms to its end, waits a second
 * there, and starts over. Another item selected starts from the left. In
 * a selector, the mark's column stays clear of the text.
 */
static void test_list_page_hscroll()
{
	static uint8_t bitmap[] = { 0xa8 };
	static GFXglyph glyphs[] = { { 0, 3, 2, 4, 0, -2 } };
	static const GFXfont gfx = { bitmap, glyphs, 'A', 'A', 8 };
	static const char *const options[] = { "AAAAAAAAAA" };
	AdafruitFont font(&gfx);
	PixmapDisplay d(32, 40);
	PageStack stack(&d, 0);
	LongMenu *m = new LongMenu(&font);

	ListPage::set_events(1, 2, 3, 4);
	m->push(&stack);
	stack.poll();
	CHECK(row_shows(d, 1, 0, 30));

	poll_after(stack, 1050);
	CHECK(row_shows(d, 1, 2, 30) && d.get_pixel(0, 19));
	/* Only the selected row, 18 to 26, goes to the display */
	CHECK(d.area_x == 0 && d.area_y == 18 && d.area_w == 32 && d.area_h == 9);
	for (int i = 0; i < 4; i++)
		poll_after(stack, 90);
	CHECK(row_shows(d, 1, 10, 30));
	/* At its end it waits, then starts over */
	poll_after(stack, 90);
	CHECK(row_shows(d, 1, 10, 30));
	poll_after(stack, 1000);
	CHECK(row_shows(d, 1, 0, 30));

	/* Away and back: from the left again, and the item left behind
	 * isn't scrolled
	 */
	poll_after(stack, 1050);
	CHECK(row_shows(d, 1, 2, 30));
	stack.event(event_t { 2, nullptr });
	CHECK(m->selection() == 1);
	CHECK(d.get_pixel(1, 19) && !d.get_pixel(2, 19) && d.get_pixel(3, 19));
	stack.event(event_t { 1, nullptr });
	CHECK(row_shows(d, 1, 0, 30));

	/* A selector: the text from column 5, after the mark (a square of
	 * 2 at column 1), scrolls by 14; the columns of the mark and the
	 * gap after it stay white, the mark black
	 */
	(new ListPageSelector(&font, &font, "A\nAA", options, 1, 0, nullptr, nullptr, 7))->push(&stack);
	CHECK(row_shows(d, 5, 0, 30));
	poll_after(stack, 1050);
	CHECK(row_shows(d, 5, 2, 30));
	CHECK(d.get_pixel(0, 19) && !d.get_pixel(1, 19) && !d.get_pixel(2, 20) &&
	      d.get_pixel(3, 19) && d.get_pixel(4, 19));
	stack.event(event_t { 4, nullptr });

	m->pop();
	ListPage::set_events(0, 0, 0, 0);
}

/* Records the events it gets: their types as digits, and their data */
struct LogRecv : public EventReceiver {
	char log[32] = "";
	event_data_t data;
	bool event(const event_t &ev) override
	{
		size_t n = strlen(log);
		log[n] = '0' + ev.type;
		log[n + 1] = 0;
		data = ev.data;
		return true;
	}
};

/*
 * A selector over a list page: the current option marked with a square
 * left of its text, which moves right to make room; choosing pops it and
 * sends the index, going back or its back item sends CANCELLED. The
 * font's ascent is 2: a square of 2 at column 1, the text from column 5.
 * Only the first row (18 to 26) is checked to the pixel, so that the
 * rows' spacing doesn't matter.
 */
static void test_list_selector()
{
	static uint8_t bitmap[] = { 0xa8 };
	static GFXglyph glyphs[] = { { 0, 3, 2, 4, 0, -2 } };
	static const GFXfont gfx = { bitmap, glyphs, 'A', 'A', 8 };
	static const char *const options[] = { "A", "AA", "A" };
	AdafruitFont font(&gfx);
	PixmapDisplay d(32, 40);
	PageStack stack(&d, 0);
	bool deleted = false;
	TestMenu *under = new TestMenu(&font, &deleted);
	LogRecv recv;

	ListPage::set_events(1, 2, 3, 4);
	under->push(&stack);

	/* Option 0 current, so selected: the square black on the
	 * inversion, the text after it
	 */
	(new ListPageSelector(&font, &font, "A\nAA", options, 3, 0, "AA", &recv, 7))->push(&stack);
	CHECK(d.get_pixel(0, 19) && !d.get_pixel(1, 19) && !d.get_pixel(2, 20) &&
	      d.get_pixel(3, 19) && d.get_pixel(4, 20));
	CHECK(!d.get_pixel(5, 19) && d.get_pixel(6, 19) && !d.get_pixel(7, 19));
	CHECK(d.get_pixel(5, 20) && !d.get_pixel(6, 20));

	/* Down: the square white, on black; the second row, selected, has
	 * none (its mark's place is white, inverted, in either spacing)
	 */
	stack.event(event_t { 2, nullptr });
	CHECK(!d.get_pixel(0, 19) && d.get_pixel(1, 19) && d.get_pixel(2, 20) &&
	      !d.get_pixel(3, 19));
	CHECK(d.get_pixel(5, 19) && !d.get_pixel(6, 19) && d.get_pixel(7, 19));
	CHECK(d.get_pixel(1, 29));

	/* Chosen: closed, the index sent, the page under it on top */
	stack.event(event_t { 3, nullptr });
	CHECK(!strcmp(recv.log, "7") && recv.data.u32 == 1);
	stack.event(event_t { 2, nullptr });
	CHECK(under->selection() == 1);

	/* Its back item cancels */
	(new ListPageSelector(&font, &font, "A", options, 3, 2, "AA", &recv, 7))->push(&stack);
	stack.event(event_t { 2, nullptr });
	stack.event(event_t { 3, nullptr });
	CHECK(!strcmp(recv.log, "77") && recv.data.u32 == ListPageSelector::CANCELLED);

	/* So does back; with no current option, nothing is marked and the
	 * selection starts at the top
	 */
	(new ListPageSelector(&font, &font, "A\nAA", options, 3, 3, nullptr, &recv, 7))->push(&stack);
	stack.event(event_t { 2, nullptr });
	CHECK(!d.get_pixel(1, 19) && !d.get_pixel(2, 20));
	stack.event(event_t { 4, nullptr });
	CHECK(!strcmp(recv.log, "777") && recv.data.u32 == ListPageSelector::CANCELLED);
	CHECK(under->selection() == 1);

	under->pop();
	CHECK(deleted);
}

/* Run loop for ms milliseconds */
static void poll_loop_for(PollLoop &loop, int ms)
{
	TimeStamp end = TimeStamp::timeout_ms(ms);

	while (!end.reached()) {
		loop.poll();
		sleep_ms(1);
	}
}

/*
 * Polled event GPIOs, on fake pins that are active low: debouncing,
 * active and inactive events, and a long press. Events 1 active, 2
 * inactive, 3 long press.
 */
static void test_event_gpio()
{
	PollLoop loop;
	LogRecv r, r2;
	bool level = true, level2 = true;
	PolledEventGpio g(FakePin(&level), false, &r, 1, 2, 20, 3, 300);
	PolledEventGpio g2(FakePin(&level2), false, &r2, 1, 2);
	/* Autorepeat after 100 ms, every 50 ms */
	LogRecv r3;
	bool level3 = true;
	PolledEventGpio g3(FakePin(&level3), false, &r3, 1, 2, 0, 0, 0, 100, 50);

	g.attach(&loop);
	g2.attach(&loop);
	g3.attach(&loop);

	/* A glitch shorter than the debounce time is ignored */
	level = false;
	poll_loop_for(loop, 5);
	level = true;
	poll_loop_for(loop, 40);
	CHECK(!strcmp(r.log, "") && !g.is_active());

	/* A short press: active on release, then inactive */
	level = false;
	poll_loop_for(loop, 40);
	CHECK(g.is_active() && !strcmp(r.log, ""));
	level = true;
	poll_loop_for(loop, 40);
	CHECK(!g.is_active() && !strcmp(r.log, "12"));
	CHECK(r.data.ptr == static_cast<EventGpio *>(&g));

	/* A long press: the long press event while held, inactive on
	 * release
	 */
	r.log[0] = 0;
	level = false;
	poll_loop_for(loop, 360);
	CHECK(g.is_active() && !strcmp(r.log, "3"));
	level = true;
	poll_loop_for(loop, 40);
	CHECK(!strcmp(r.log, "32"));

	/* No debouncing, no long press: active and inactive at once */
	level2 = false;
	loop.poll();
	CHECK(g2.is_active() && !strcmp(r2.log, "1"));
	level2 = true;
	loop.poll();
	CHECK(!g2.is_active() && !strcmp(r2.log, "12"));

	/* Autorepeat: at once, then at 100, 150 and 200 ms; none after
	 * release. A short press doesn't repeat.
	 */
	level3 = false;
	poll_loop_for(loop, 225);
	CHECK(!strcmp(r3.log, "1111"));
	level3 = true;
	poll_loop_for(loop, 100);
	CHECK(!strcmp(r3.log, "11112"));
	level3 = false;
	poll_loop_for(loop, 50);
	level3 = true;
	poll_loop_for(loop, 10);
	CHECK(!strcmp(r3.log, "1111212"));
}

struct QNode : public SharedQueueNode {
	int producer;
	int seq;
};

/*
 * SharedQueue: FIFO order, empty, and producers on several threads with a
 * consumer taking at the same time: every node once, each producer's in
 * order
 */
static void test_shared_queue()
{
	SharedQueue q;
	QNode n[3];

	CHECK(!q.pop());
	for (int i = 0; i < 3; i++) {
		n[i].seq = i;
		q.push(&n[i]);
	}
	CHECK(q.pop() == &n[0]);
	q.push(&n[0]);
	CHECK(q.pop() == &n[1] && q.pop() == &n[2] && q.pop() == &n[0]);
	CHECK(!q.pop() && !q.pop());

	const int PRODUCERS = 4, COUNT = 2000;
	static QNode nodes[PRODUCERS][COUNT];
	std::thread threads[PRODUCERS];

	for (int p = 0; p < PRODUCERS; p++)
		threads[p] = std::thread([&q, p]() {
			for (int i = 0; i < COUNT; i++) {
				nodes[p][i].producer = p;
				nodes[p][i].seq = i;
				q.push(&nodes[p][i]);
			}
		});

	int next[PRODUCERS] = { 0 }, got = 0, bad = 0;
	TimeStamp end = TimeStamp::timeout_ms(20000);
	while (got < PRODUCERS * COUNT && !end.reached()) {
		QNode *e = static_cast<QNode *>(q.pop());
		if (!e) {
			/* Let the producers run (valgrind runs one thread
			 * at a time)
			 */
			std::this_thread::yield();
			continue;
		}
		if (e->seq != next[e->producer])
			bad++;
		next[e->producer] = e->seq + 1;
		got++;
	}
	for (int p = 0; p < PRODUCERS; p++)
		threads[p].join();
	CHECK(got == PRODUCERS * COUNT && bad == 0 && !q.pop());
}

/*
 * Async events: queued, then delivered when the queue is polled, oldest
 * first; throttled to the emitter's number of events; sent from another
 * thread; and (with TDL_DEBUG) an emitter destroyed with an event still
 * queued aborts
 */
static void test_async_event()
{
	PollLoop loop;
	AsyncEventQueue q;
	LogRecv r;
	int data;

	q.attach(&loop);
	{
		AsyncEventEmitter e(&q, &r, 2);

		CHECK(e.emit_async(1) && e.emit_async(2, &data));
		/* Both of its events are queued: dropped */
		CHECK(!e.emit_async(3));
		CHECK(!strcmp(r.log, ""));
		loop.poll();
		CHECK(!strcmp(r.log, "12") && r.data.ptr == &data);

		/* Back with the emitter: it can send again */
		CHECK(e.emit_async(4));
		loop.poll();
		CHECK(!strcmp(r.log, "124"));

		/* From another thread, while the queue is polled here */
		int sent = 0;
		r.log[0] = 0;
		std::thread t([&e, &sent]() {
			for (int i = 0; i < 20; i++) {
				while (!e.emit_async(5))
					std::this_thread::yield();
				sent++;
			}
		});
		TimeStamp end = TimeStamp::timeout_ms(20000);
		while (strlen(r.log) < 20 && !end.reached()) {
			loop.poll();
			std::this_thread::yield();
		}
		t.join();
		loop.poll();
		CHECK(sent == 20 && strlen(r.log) == 20);
	}

	/* Destroyed with an event still queued */
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		AsyncEventEmitter *e = new AsyncEventEmitter(&q, &r, 1);
		e->emit_async(1);
		delete e;
		_exit(0);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

/* Reads the shared state when told it changed */
struct StateRecv : public EventReceiver {
	std::atomic<uint32_t> *state;
	uint32_t seen = 0;
	unsigned int events = 0;
	bool event(const event_t &) override
	{
		seen = state->load(std::memory_order_relaxed);
		events++;
		return true;
	}
};

/*
 * State and a single "changed" event, across threads: whatever the
 * events dropped, the last change is always seen. (On a host that orders
 * strongly, x86, this passes even without the fences; they are for the
 * weaker ones, ARM.)
 */
static void test_async_event_state()
{
	const uint32_t N = 200000;
	PollLoop loop;
	AsyncEventQueue q;
	std::atomic<uint32_t> state(0);
	StateRecv r;
	std::atomic<bool> done(false);

	r.state = &state;
	q.attach(&loop);
	AsyncEventEmitter e(&q, &r, 1);
	std::thread t([&]() {
		for (uint32_t i = 1; i <= N; i++) {
			state.store(i, std::memory_order_relaxed);
			e.emit_async(1);
		}
		done.store(true);
	});
	while (!done.load())
		loop.poll();
	t.join();
	loop.poll();
	CHECK(r.seen == N);
	CHECK(r.events > 0 && r.events <= N);
}

/* A device's state, as bitfields: an epoch, a handler, three LEDs */
struct TestDevState {
	uint32_t	epoch : 7;
	uint32_t	handler : 8;
	uint32_t	leds : 3;
};

/* Two counters, one per thread */
struct TestCounters {
	uint32_t	a : 15;
	uint32_t	b : 15;
	uint32_t	flag : 1;
};

/*
 * A shared word: an integer, changed in place, each change returning the
 * value as it was; a struct of bitfields, its epoch wrapping inside its
 * field; two threads each counting in their own field of one word while
 * a third flips a flag, no update lost; and a mailbox, posted to only
 * when empty and taken by exchange, every value arriving once, in order.
 */
static void test_shared_word()
{
	SharedWord<> w(0x80000000u);

	CHECK(w.update([](uint32_t &v) { v |= 0x3; }) == 0x80000000u && w.load() == 0x80000003u);
	CHECK(w.update([](uint32_t &v) { v &= ~1u; }) == 0x80000003u && w.load() == 0x80000002u);
	CHECK(w.update([](uint32_t &v) { v += 0x10; }) == 0x80000002u &&
	      w.load() == 0x80000012u);
	CHECK(w.exchange(7) == 0x80000012u && w.load() == 7);
	CHECK(!w.compare_exchange(6, 9) && w.load() == 7);
	CHECK(w.compare_exchange(7, 9) && w.load() == 9);

	SharedWord<TestDevState> d;
	TestDevState s = d.load();
	CHECK(s.epoch == 0 && s.handler == 0 && s.leds == 0);
	d.update([](TestDevState &v) { v.handler = 2; v.leds = 5; });
	for (int i = 0; i < 130; i++)
		d.update([](TestDevState &v) { v.epoch++; });
	s = d.load();
	CHECK(s.epoch == 2 && s.handler == 2 && s.leds == 5);

	const uint32_t N = 100000;
	SharedWord<TestCounters> c;
	std::thread ta([&c]() {
		for (uint32_t i = 0; i < N; i++)
			c.update([](TestCounters &v) { v.a++; });
	});
	std::thread tb([&c]() {
		for (uint32_t i = 0; i < N; i++)
			c.update([](TestCounters &v) { v.b++; });
	});
	for (uint32_t i = 0; i < N; i++)
		c.update([](TestCounters &v) { v.flag = !v.flag; });
	ta.join();
	tb.join();
	TestCounters t = c.load();
	CHECK(t.a == (N & 0x7fff) && t.b == (N & 0x7fff) && t.flag == 0);

	/* The mailbox: 0 is empty, so the values posted are 1 to N */
	SharedWord<> box;
	std::atomic<bool> bad(false);
	std::thread post([&box]() {
		for (uint32_t v = 1; v <= N; v++)
			while (!box.compare_exchange(0, v))
				std::this_thread::yield();
	});
	uint32_t want = 1;
	while (want <= N) {
		uint32_t v = box.exchange(0);
		if (!v) {
			std::this_thread::yield();
			continue;
		}
		if (v != want)
			bad = true;
		want = v + 1;
	}
	post.join();
	CHECK(!bad && box.load() == 0);
}

/*
 * Shared bits: each operation on one bit, alone, and what the test-and
 * ones return; then two threads each flipping their own bit while a third
 * flips bit 31, none of them ever seeing its bit changed by the others.
 */
static void test_shared_bits()
{
	SharedBits b(0x80000000u);

	CHECK(b.read_bit(31) && !b.read_bit(0));
	b.set_bit(0);
	CHECK(b.load() == 0x80000001u && b.read_bit(0));
	b.set_bit(0);
	CHECK(b.load() == 0x80000001u);
	b.clear_bit(31);
	CHECK(b.load() == 1 && !b.read_bit(31));
	CHECK(!b.test_and_set_bit(5) && b.load() == 0x21);
	CHECK(b.test_and_set_bit(5) && b.load() == 0x21);
	CHECK(b.test_and_clear_bit(5) && b.load() == 1);
	CHECK(!b.test_and_clear_bit(5) && b.load() == 1);
	CHECK(b.exchange(0) == 1 && b.load() == 0);

	const uint32_t N = 100000;
	std::atomic<bool> bad(false);
	auto flip = [&b, &bad, N](unsigned int n) {
		for (uint32_t i = 0; i < N; i++)
			if (b.test_and_set_bit(n) || !b.test_and_clear_bit(n))
				bad = true;
	};
	std::thread t0(flip, 0);
	std::thread t1(flip, 1);
	flip(31);
	t0.join();
	t1.join();
	CHECK(!bad && b.load() == 0);
}

/*
 * SharedFifo: order, full and empty with the indices wrapping, room(), and a producer and a
 * consumer on two threads with nothing lost or duplicated
 */
static void test_shared_fifo()
{
	SharedFifo<uint32_t, 3> f;

	CHECK(f.empty() && !f.peek() && f.room() == 3);
	for (uint32_t round = 0; round < 5; round++) {
		for (uint32_t i = 0; i < 3; i++)
			CHECK(f.try_push(round * 10 + i));
		CHECK(!f.try_push(99) && f.room() == 0 && !f.empty());
		CHECK(f.peek() && *f.peek() == round * 10);
		f.pop();
		CHECK(f.room() == 1 && f.try_push(round * 10 + 3) && !f.try_push(99));
		for (uint32_t i = 1; i < 4; i++) {
			CHECK(f.peek() && *f.peek() == round * 10 + i);
			f.pop();
		}
		CHECK(f.empty() && !f.peek() && f.room() == 3);
	}

	const uint32_t COUNT = 20000;
	static SharedFifo<uint32_t, 7> q;
	std::thread producer([]() {
		for (uint32_t i = 0; i < COUNT; )
			if (q.try_push(i))
				i++;
			else
				std::this_thread::yield();
	});

	uint32_t next = 0, bad = 0;
	TimeStamp end = TimeStamp::timeout_ms(20000);
	while (next < COUNT && !end.reached()) {
		const uint32_t *v = q.peek();
		if (!v) {
			std::this_thread::yield();
			continue;
		}
		if (*v != next)
			bad++;
		next = *v + 1;
		q.pop();
	}
	producer.join();
	CHECK(next == COUNT && bad == 0 && q.empty());
}

/*
 * Pen width: lines centred, the extra pixel of an even width right or
 * down, with square ends; rect() and rect_by() grow inward, rect_to()
 * outward; fills ignore it
 */
static void test_pen_width()
{
	Pixmap *pm = Pixmap::alloc(16, 16, fmt_mono);
	Pen *pen = pm->create_pen();

	/* Horizontal, 3 wide: one row each side, one more pixel each end */
	pen->set_width(3);
	pen->line(2, 5, 6, 5);
	CHECK(count_lit(*pm) == 7 * 3);
	CHECK(pm->get_pixel(1, 4) && pm->get_pixel(7, 6) && !pm->get_pixel(0, 5) &&
	      !pm->get_pixel(4, 3) && !pm->get_pixel(4, 7));
	pm->clear();

	/* Horizontal, 2 wide: the extra row and column go down and right */
	pen->set_width(2);
	pen->line(6, 5, 2, 5);
	CHECK(count_lit(*pm) == 6 * 2);
	CHECK(pm->get_pixel(2, 5) && pm->get_pixel(7, 6) && !pm->get_pixel(4, 4) &&
	      !pm->get_pixel(1, 5));
	pm->clear();

	/* Vertical, 2 wide */
	pen->line(5, 2, 5, 6);
	CHECK(count_lit(*pm) == 2 * 6);
	CHECK(pm->get_pixel(5, 2) && pm->get_pixel(6, 7) && !pm->get_pixel(4, 4));
	pm->clear();

	/* Diagonal, 2 wide: a 2 by 2 square on each of its 4 pixels, each
	 * overlapping the next by one pixel
	 */
	pen->line(0, 0, 3, 3);
	CHECK(count_lit(*pm) == 4 * 4 - 3);
	CHECK(pm->get_pixel(4, 4) && pm->get_pixel(1, 0) && pm->get_pixel(0, 1) &&
	      !pm->get_pixel(2, 0));
	pm->clear();

	/* rect() grows inward: 8 by 6 at (1, 1), 2 wide, leaves 4 by 2 */
	pen->rect(1, 1, 8, 6);
	CHECK(count_lit(*pm) == 8 * 6 - 4 * 2);
	CHECK(pm->get_pixel(1, 1) && pm->get_pixel(8, 6) && !pm->get_pixel(9, 7) &&
	      !pm->get_pixel(3, 3) && pm->get_pixel(2, 2));
	pm->clear();

	/* Too thick to leave an inside: all of it */
	pen->rect(1, 1, 4, 6);
	CHECK(count_lit(*pm) == 4 * 6);
	pm->clear();

	/* rect_by() too, and the cursor ends on the opposite corner */
	pen->moveto(1, 1);
	pen->rect_by(8, 6);
	CHECK(count_lit(*pm) == 8 * 6 - 4 * 2 && pen->get_x() == 8 && pen->get_y() == 6);
	pm->clear();

	/* rect_to() grows outward: the corners (3, 3) and (6, 5) are the
	 * inner edge, the outline goes from (2, 2) to (7, 6)
	 */
	pen->moveto(3, 3);
	pen->rect_to(6, 5);
	CHECK(count_lit(*pm) == 6 * 5 - 2 * 1);
	CHECK(pm->get_pixel(2, 2) && pm->get_pixel(7, 6) && pm->get_pixel(3, 3) &&
	      pm->get_pixel(6, 5) && !pm->get_pixel(4, 4) && !pm->get_pixel(5, 4) &&
	      !pm->get_pixel(1, 1) && !pm->get_pixel(8, 7));
	CHECK(pen->get_x() == 6 && pen->get_y() == 5);
	pm->clear();

	/* Fills ignore it */
	pen->fill_rect(1, 1, 3, 2);
	CHECK(count_lit(*pm) == 3 * 2);

	/* Back to 1 */
	pm->clear();
	pen->set_width(0);
	pen->line(2, 5, 6, 5);
	CHECK(count_lit(*pm) == 5);

	delete pen;
	delete pm;
}

/* A page that counts what is done to it */
struct CountPage : public Page {
	int draws = 0, covers = 0, uncovers = 0;
	void draw() override { draws++; }
	void covered() override { covers++; }
	void uncovered() override { uncovers++; Page::uncovered(); }
	using Page::refresh;
};

/*
 * Pages covered and uncovered: covered() when a page is pushed on top,
 * uncovered() (drawing by default) when it is popped, is_covered(), and
 * refresh() drawing only a page on top of an unblanked display
 */
static void test_page_cover()
{
	PixmapDisplay d(16, 16);
	PageStack stack(&d, 0);
	CountPage *a = new CountPage(), *b = new CountPage();

	CHECK(a->is_covered());		/* on no stack */
	a->push(&stack);
	CHECK(!a->is_covered() && a->draws == 1 && a->covers == 0);

	b->push(&stack);
	CHECK(a->is_covered() && !b->is_covered());
	CHECK(a->covers == 1 && a->draws == 1 && b->draws == 1);

	/* Covered: refresh() draws nothing */
	a->refresh();
	CHECK(a->draws == 1);
	b->refresh();
	CHECK(b->draws == 2);

	/* b goes: a is uncovered, and drawn by default */
	b->pop();
	CHECK(!a->is_covered() && a->uncovers == 1 && a->draws == 2);

	/* Blanked: cleared, refreshed and off; uncovered, but not drawn */
	b = new CountPage();
	b->push(&stack);
	d.fb->set_pixel(3, 3, 1);
	int refreshes = d.refreshes;
	stack.blank();
	CHECK(!d.enabled && d.refreshes == refreshes + 1 && !d.get_pixel(3, 3));
	b->pop();
	CHECK(a->uncovers == 2 && a->draws == 2);

	/* Unblanked: drawn, then on */
	stack.unblank();
	CHECK(a->draws == 3 && d.enabled);

	/* Only the top page can be popped */
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		CountPage *c = new CountPage();
		c->push(&stack);
		a->pop();
		_exit(0);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);

	a->pop();
}

/* A page that counts blanked() calls in an int of the test (it may be
 * gone), and pops itself on them if asked
 */
struct IdlePage : public CountPage {
	int *blanks;
	bool pops;
	IdlePage(int *blanks, bool pops) : blanks(blanks), pops(pops) { }
	void blanked() override
	{
		(*blanks)++;
		if (pops)
			pop();
	}
};

/*
 * blanked(): called on every page from the top down; pages that pop
 * themselves unwind the stack until one stays
 */
static void test_page_blanked()
{
	PixmapDisplay d(16, 16);
	PageStack stack(&d, 0);
	int na = 0, nb = 0, nc = 0, ne = 0, nf = 0;
	IdlePage *a = new IdlePage(&na, false), *b = new IdlePage(&nb, true);
	IdlePage *c = new IdlePage(&nc, true);

	a->push(&stack);
	b->push(&stack);
	c->push(&stack);
	stack.blank();
	CHECK(nc == 1 && nb == 1 && na == 1);
	CHECK(!a->is_covered());	/* back to a, b and c deleted */
	stack.unblank();

	/* One that stays stops the unwinding: the pages under it are
	 * told, but can't pop
	 */
	IdlePage *e = new IdlePage(&ne, false), *f = new IdlePage(&nf, true);
	e->push(&stack);
	f->push(&stack);
	stack.blank();
	CHECK(nf == 1 && ne == 1 && na == 2);
	CHECK(!e->is_covered() && a->is_covered());
	stack.unblank();

	e->pop();
	a->pop();
}

/* diff_ms() used to compute from an uninitialised variable */
static void test_time()
{
	TimeStamp a = TimeStamp::from_us(1000);

	CHECK(a.diff_ms(TimeStamp::from_us(5500)) == 4);
	CHECK(TimeStamp::from_us(5500).diff_ms(a) == -4);
	CHECK(a.diff_ms(a) == 0);
	/* Less than a millisecond apart is not "the same time" */
	CHECK(a.diff_ms(TimeStamp::from_us(1001)) == 1);
	CHECK(a.diff_ms(TimeStamp::from_us(999)) == -1);
	CHECK(a.diff_us(TimeStamp::from_us(5500)) == 4500);
	CHECK(TimeStamp::from_ms(3).get_us() == 3000);

	TimeStamp t0 = TimeStamp::now();
	Tdl::sleep_ms(20);
	int64_t d = t0.diff_ms(TimeStamp::now());
	CHECK(d >= 20 && d < 1000);
}

/*
 * The generic GPIOPin wrapper reported an invalid backend pin as valid
 */
static void test_gpio()
{
	bool level = false;
	GPIOPin good = FakePin(&level);
	GPIOPin bad = FakePin(nullptr);

	CHECK(good.is_valid());
	good.set(true);
	CHECK(level && good.get());
	CHECK(!bad.is_valid());
	bad.set(true);		/* must be harmless */
	CHECK(!GPIOPin::INVALID().is_valid());
}

/*
 * SH1106: the destructor freed an uninitialised pointer when setup() was
 * never called, and a second setup() leaked the frame buffer (valgrind
 * sees both).
 */
static void test_sh1106()
{
	{
		FakeSSD1306 hw(true);
		DispSH1106 d(&hw);
		d.refresh();
		d.clear();
		CHECK(hw.xfers == 0);
	}

	FakeSSD1306 hw(true);
	DispSH1106 d(&hw);

	CHECK(d.setup() == 0);
	CHECK(d.setup() == 0);
	CHECK(hw.on);
	d.set_pixel(0, 0, 1);
	d.set_pixel(127, 63, 1);
	d.set_pixel(5, 10, 1);
	d.refresh();
	/* The 128 visible columns start at column 2 of the 132 */
	CHECK(hw.ram[0][2] == 0x01 && hw.ram[7][129] == 0x80 && hw.ram[1][7] == 0x04);
	int lit = 0;
	for (int p = 0; p < 8; p++)
		for (int x = 2; x < 130; x++)
			lit += __builtin_popcount(hw.ram[p][x]);
	CHECK(lit == 3);
	CHECK(hw.unknown == 0 && !hw.pending());
}

/* Gives the tests access to the command list interpreter */
class TestSSD1351 : public DispSSD1351 {
public:
	using DispSSD1351::DispSSD1351;
	int run(const uint8_t *list, size_t len) { return commands(list, len); }
};

static int64_t timed_cmd(TestSSD1351 &d, uint8_t flags)
{
	const uint8_t list[] = { 0x00, flags };
	TimeStamp t0 = TimeStamp::now();
	CHECK(d.run(list, sizeof(list)) == 0);
	return t0.diff_us(TimeStamp::now());
}

/*
 * SPI displays. An image hanging off the panel was sent with a window of
 * its full size at its unclipped position while only the visible pixels
 * followed. And the 10 ms delay flag of the command lists never matched.
 */
static void test_spi_display()
{
	FakeSSD1351 hw;
	TestSSD1351 d(&hw, FakePin(&hw.dc));

	CHECK(d.setup() == 0);
	CHECK(hw.bad == 0 && hw.selected == 0);
	for (int y = 0; y < 128; y++)
		for (int x = 0; x < 128; x++)
			if (hw.ram[y][x] != 0)
				{ CHECK(hw.ram[y][x] == 0); return; }

	Pixmap *src = Pixmap::alloc(8, 8, fmt_16bpp);
	for (int y = 0; y < 8; y++)
		for (int x = 0; x < 8; x++)
			src->set_pixel(x, y, 0x1000 + src_val(x, y));

	static const int offs[] = { -9, -8, -3, 0, 60, 123, 127, 128, 140 };
	for (int ox : offs)
	for (int oy : offs) {
		d.clear();
		unsigned long before = hw.pixels;
		d.draw_image(src, ox, oy);

		int bad = 0, visible = 0;
		for (int y = 0; y < 128; y++)
			for (int x = 0; x < 128; x++) {
				int sx = x - ox, sy = y - oy;
				uint16_t want = 0;
				if (sx >= 0 && sx < 8 && sy >= 0 && sy < 8) {
					want = 0x1000 + src_val(sx, sy);
					visible++;
				}
				if (hw.ram[y][x] != want)
					bad++;
			}
		if (bad || hw.pixels - before != (unsigned long)visible)
			printf("  SPI draw at (%d,%d): %d wrong pixels, %lu sent for %d visible\n",
			       ox, oy, bad, hw.pixels - before, visible);
		CHECK(bad == 0);
		CHECK(hw.pixels - before == (unsigned long)visible);
	}
	CHECK(hw.bad == 0 && hw.selected == 0);
	delete src;

	/* Single pixels, and one outside */
	d.clear();
	d.set_pixel(127, 127, 0xabcd);
	d.set_pixel(128, 0, 0xffff);
	CHECK(hw.ram[127][127] == 0xabcd && hw.ram[0][0] == 0 && hw.bad == 0);

	/* Delay flags of the command lists: 1 ms, 10 ms, 100 ms, none */
	int64_t us;
	us = timed_cmd(d, 0x00);
	CHECK(us < 1000);
	us = timed_cmd(d, 0x40);
	CHECK(us >= 1000 && us < 10000);
	us = timed_cmd(d, 0xc0);
	CHECK(us >= 10000 && us < 100000);
	us = timed_cmd(d, 0x80);
	CHECK(us >= 100000 && us < 500000);
	/* Truncated lists are refused */
	const uint8_t trunc1[] = { 0x15 }, trunc2[] = { 0x15, 2, 0 };
	CHECK(d.run(trunc1, sizeof(trunc1)) == ERR_PARAM);
	CHECK(d.run(trunc2, sizeof(trunc2)) == ERR_PARAM);
}

/*
 * ILI9341: defaulted to the SSD1351's 128x128, and sent its init sequence
 * right after a software reset, which the chip ignores for 5 ms (120 ms
 * for some commands).
 */
static void test_ili9341()
{
	FakeSSD1351 hw;		/* Only a sink for this driver */
	DispILI9341 d(&hw, FakePin(&hw.dc));

	CHECK(d.get_width() == 240 && d.get_height() == 320);

	TimeStamp t0 = TimeStamp::now();
	CHECK(d.setup() == 0);
	/* 150 ms after the reset, 100 ms each after sleep out and display on */
	CHECK(t0.diff_ms(TimeStamp::now()) >= 350);
	CHECK(hw.selected == 0);
}

static const struct {
	const char *name;
	void (*fn)();
} tests[] = {
	{ "blit",	test_blit_clipping },
	{ "formats",	test_formats },
	{ "pen",	test_pen },
	{ "penwidth",	test_pen_width },
	{ "text",	test_text },
	{ "list",	test_list },
	{ "event",	test_event },
	{ "poll",	test_poll },
	{ "listpage",	test_list_page },
	{ "contrast",	test_page_contrast },
	{ "subtitle",	test_list_page_subtitle },
	{ "lastrow",	test_list_page_last_row },
	{ "dim",	test_list_page_dim },
	{ "hscroll",	test_list_page_hscroll },
	{ "selector",	test_list_selector },
	{ "pagecover",	test_page_cover },
	{ "pageblank",	test_page_blanked },
	{ "eventgpio",	test_event_gpio },
	{ "sharedqueue",	test_shared_queue },
	{ "async",	test_async_event },
	{ "asyncstate",	test_async_event_state },
	{ "sharedword",	test_shared_word },
	{ "sharedbits",	test_shared_bits },
	{ "sharedfifo",	test_shared_fifo },
	{ "time",	test_time },
	{ "gpio",	test_gpio },
	{ "sh1106",	test_sh1106 },
	{ "spi",	test_spi_display },
	{ "ili9341",	test_ili9341 },
};

/* Runs all the tests, or only those named on the command line */
int main(int argc, char **argv)
{
	for (const auto &t : tests) {
		bool wanted = argc < 2;

		for (int i = 1; i < argc; i++)
			wanted |= !strcmp(argv[i], t.name);
		if (!wanted)
			continue;
		int before = g_fails;
		t.fn();
		printf("%-8s %s\n", t.name, g_fails == before ? "ok" : "FAILED");
	}
	return test_result();
}
