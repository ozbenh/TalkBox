#include <cstring>

#include "tdl_image.h"
#include "tdl_pen.h"

using namespace Tdl;

Tdl::Image::Image(coord_t width, coord_t height, image_format_t format,
		  img_flags_t flags)
	: m_width(width), m_height(height), m_format(format), m_flags(flags)
{
}

uint32_t Tdl::Image::_conv_pixel(uint32_t p,
				 image_format_t src_fmt,
				 image_format_t dst_fmt)
{
	// XXX TODO: Some more fast(er) path for common cases ? */
	if (dst_fmt == fmt_mono)
		return p ? 1 : 0;

	switch (src_fmt) {
	case fmt_mono:
		p = p ? 0x00ffffff : 0;
		break;
	case fmt_4bpp_gray:
		p = (p << 20) | (p << 16) | (p << 12) | (p << 8) | (p << 4) | p;
		break;
	case fmt_8bpp_gray:
		p = (p << 16) | (p << 8) | p;
		break;
	case fmt_16bpp:
		/* Each field is extended to 8 bits by repeating its top bits */
		p = (p & 0xf800) << 8 | (p & 0xe000) << 3 |
		    (p & 0x07e0) << 5 | (p & 0x0600) >> 1 |
		    (p & 0x001f) << 3 | (p & 0x001c) >> 2;
		break;
	default:
	case fmt_32bpp:
		break;
	}
	switch (dst_fmt) {
	case fmt_4bpp_gray:
		/* XXX This is ... simplistic ... A proper conversion would be
		 * 29.9% red, 58.7% green and 11.4% blue, but the simplistic
		 * approach is much faster
		 */
		p = ((p & 0xff) + ((p >> 8) & 0xff) + ((p >> 16) & 0xff)) / 3;
		return p >> 4;
	case fmt_8bpp_gray:
		return ((p & 0xff) + ((p >> 8) & 0xff) + ((p >> 16) & 0xff)) / 3;
	case fmt_16bpp:
		return ((p >> 8) & 0xf800) | ((p >> 5) & 0x07e0) | ((p >> 3) & 0x001f);
	default:
	case fmt_32bpp:
		return p;
	}
}

void Tdl::Image::clear()
{
	/* Dumb default implementation */
	coord_t x, y, w, h;
	uint32_t p = conv_pixel(0, fmt_mono, m_format);

	w = m_width;
	h = m_height;

	/* Dumb dumb dumb implementation... we can do faster using
	 * shifts & masks and accessing the underlying pixles directly
	 * but another day...
	 */
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++)
			__set_pixel(x, y, p);
	}
}

bool Tdl::Image::clip_blit(const Image *src, coord_t *x, coord_t *y,
			   coord_t *x0, coord_t *y0, coord_t *w, coord_t *h) const
{
	*w = src->get_width();
	*h = src->get_height();
	*x0 = *y0 = 0;

	if (*x >= m_width || *y >= m_height)
		return false;
	if (*x < 0) {
		*x0 = -*x;
		if (*x0 >= *w)
			return false;
		*w -= *x0;
		*x = 0;
	}
	if (*y < 0) {
		*y0 = -*y;
		if (*y0 >= *h)
			return false;
		*h -= *y0;
		*y = 0;
	}
	if ((*x + *w) > m_width)
		*w = m_width - *x;
	if ((*y + *h) > m_height)
		*h = m_height - *y;

	return *w > 0 && *h > 0;
}

void Tdl::Image::draw_image(const Image *src, coord_t x, coord_t y)
{
	/* Dumb default implementation */
	image_format_t src_fmt = src->m_format;
	coord_t x0, y0, w, h, xl, yl;

	/* Boundary check & cropping */
	if (!clip_blit(src, &x, &y, &x0, &y0, &w, &h))
		return;

	/* Dumb dumb dumb implementation... we can do faster using
	 * shifts & masks and accessing the underlying pixles directly
	 * but another day...
	 */
	for (yl = 0; yl < h; yl++) {
		for (xl = 0; xl < w; xl++) {
			uint32_t p = src->__get_pixel(xl + x0, yl + y0);
			__set_pixel(x + xl, y + yl,
				    conv_pixel(p, src_fmt, m_format));
		}
	}
}

void Tdl::Image::blend_image(const Image *src, coord_t x, coord_t y, uint32_t bpix)
{
	/* Dumb default implementation */
	image_format_t src_fmt = src->m_format;
	coord_t x0, y0, w, h, xl, yl;

	/* Boundary check & cropping */
	if (!clip_blit(src, &x, &y, &x0, &y0, &w, &h))
		return;

	/* Dumb dumb dumb implementation... we can do faster using
	 * shifts & masks and accessing the underlying pixles directly
	 * but another day...
	 */
	for (yl = 0; yl < h; yl++) {
		for (xl = 0; xl < w; xl++) {
			uint32_t p = src->__get_pixel(xl + x0, yl + y0);
			if (p == bpix)
				continue;
			__set_pixel(x + xl, y + yl,
				    conv_pixel(p, src_fmt, m_format));
		}
	}
}

Pen * Tdl::Image::create_pen(uint32_t colour,
			     coord_t cursor_x, coord_t cursor_y,
			     const Rect *zone)
{
	return new Pen(this, colour, cursor_x, cursor_y);
}

Tdl::Pixmap::Pixmap(coord_t width, coord_t height, image_format_t format,
		    uint8_t *pixels, coord_t stride)
	: Image(width, height, format),
	  m_pixels(pixels), m_stride(stride)
{
	__init();
}

Tdl::Pixmap::~Pixmap()
{
	if (m_auto_free)
		delete [] m_pixels;
}

Pixmap * Tdl::Pixmap::__create(coord_t width, coord_t height, image_format_t fmt,
			       uint8_t *pixels, coord_t stride)
{
	switch (fmt) {
	case fmt_mono:
		return new PixmapMono(width, height, pixels, stride);
	case fmt_4bpp_gray:
		return new Pixmap4BPPGray(width, height, pixels, stride);
	case fmt_8bpp_gray:
		return new Pixmap8BPPGray(width, height, pixels, stride);
	case fmt_16bpp:
		return new Pixmap16BPP(width, height, pixels, stride);
	case fmt_32bpp:
		return new Pixmap32BPP(width, height, pixels, stride);
	default:
		return nullptr;
	}
}

Pixmap * Tdl::Pixmap::create(coord_t width, coord_t height, image_format_t fmt,
			     uint8_t *pixels, coord_t stride)
{
	return __create(width, height, fmt, pixels, stride);
}

Pixmap * Tdl::Pixmap::alloc(coord_t width, coord_t height, image_format_t fmt)
{
	return __create(width, height, fmt, nullptr, width);
}

void Tdl::Pixmap::__init()
{
	m_flags = flag_can_read;

	if (m_stride == 0)
		m_stride = m_width;
	if (m_pixels == nullptr) {
		size_t size = (m_width * m_height * format_to_bpp(m_format) + 7) >> 3;
		m_pixels = new uint8_t[size];
		clear();
		m_auto_free = true;
	} else
		m_auto_free = false;
}

void Tdl::Pixmap::init(coord_t width, coord_t height, image_format_t fmt,
		       uint8_t *pixels, coord_t stride)
{
	m_width = width;
	m_height = height;
	m_format = fmt;
	m_pixels = pixels;
	m_stride = stride;

	__init();
}

void Tdl::Pixmap::clear()
{
	size_t size = (m_width * m_height * format_to_bpp(m_format) + 7) >> 3;
	memset(m_pixels, 0, size);
}

template<>
uint32_t Tdl::PixmapMono::__get_pixel(coord_t x, coord_t y) const
{
        unsigned long pixno = y * m_stride + x;
	return (m_pixels[pixno >> 3] >> (7 - (pixno & 7))) & 1;
};

template<>
void Tdl::PixmapMono::__set_pixel(coord_t x, coord_t y, uint32_t p)
{
        unsigned long pixno = y * m_stride + x;
	uint8_t *pix = &m_pixels[pixno >> 3];
	uint8_t mask = 0x80 >> (pixno & 7);
	*pix = (*pix & ~mask) | (p ? mask : 0);
}

template<>
uint32_t Tdl::Pixmap4BPPGray::__get_pixel(coord_t x, coord_t y) const
{
        unsigned long pixno = y * m_stride + x;
	/* Two pixels per byte, the first one in the high nibble */
	unsigned int shift = (pixno & 1) ? 0 : 4;
	return (m_pixels[pixno >> 1] >> shift) & 0xf;
}

template<>
void Tdl::Pixmap4BPPGray::__set_pixel(coord_t x, coord_t y, uint32_t p)
{
        unsigned long pixno = y * m_stride + x;
	uint8_t *pix = &m_pixels[pixno >> 1];
	unsigned int shift = (pixno & 1) ? 0 : 4;
	uint8_t mask = 0xf << shift;
	uint8_t val = (p & 0xf) << shift;
	*pix = (*pix & ~mask) | val;
}

template<>
uint32_t Tdl::Pixmap8BPPGray::__get_pixel(coord_t x, coord_t y) const
{
        unsigned long pixno = y * m_stride + x;
	return m_pixels[pixno];
}

template<>
void Tdl::Pixmap8BPPGray::__set_pixel(coord_t x, coord_t y, uint32_t p)
{
        unsigned long pixno = y * m_stride + x;
	m_pixels[pixno] = p;
}

template<>
uint32_t Tdl::Pixmap16BPP::__get_pixel(coord_t x, coord_t y) const
{
        unsigned long pixno = y * m_stride + x;
	/* native endian ... */
	return *(uint16_t *)&m_pixels[pixno << 1];
}

template<>
void Tdl::Pixmap16BPP::__set_pixel(coord_t x, coord_t y, uint32_t p)
{
        unsigned long pixno = y * m_stride + x;
	/* native endian ... */
	*(uint16_t *)&m_pixels[pixno << 1] = p;
}

template<>
uint32_t Tdl::Pixmap32BPP::__get_pixel(coord_t x, coord_t y) const
{
        unsigned long pixno = y * m_stride + x;
	/* native endian ... */
	return *(uint32_t *)&m_pixels[pixno << 2];
}

template<>
void Tdl::Pixmap32BPP::__set_pixel(coord_t x, coord_t y, uint32_t p)
{
        unsigned long pixno = y * m_stride + x;
	/* native endian ... */
	*(uint32_t *)&m_pixels[pixno << 2] = p;
}
