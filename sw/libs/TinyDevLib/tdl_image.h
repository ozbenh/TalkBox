#ifndef _TDL_IMAGE_H
#define _TDL_IMAGE_H

#include <cstdint>

#include "tdl_common.h"

// XXX TODO:
//
// - More pixel formats and endian control
// - Fast path blits
// - Change blend_image to have a few more op modes to do actual blending
//   rather than colour masking and/or blend with a fixed colour (ie
//   grayscale text drawing with colour pen).
// - clean up coord vs. offset, just make coord signed everywhere
// - Use different types for "raw" pixels (format specific) and
//   "abstract" pixels (u32 rgb)
// - Use a global build time define to set the format of the
//   abstract pixel for smaller/faster code

namespace Tdl {

	/* All coordinates are signed, though the top-left of an image is (0,0)
	 * so the same type can represent offsets and drawing can start out of
	 * a visible image (and be clipped)
	 */
	typedef signed int coord_t;

	/* XXX OBSOLETE A pixel offset (signed) */
	typedef signed int offset_t;

	/* An image format. 16bpp and 32bpp are native endian */
	typedef enum {
		fmt_mono,	/* Monochrome */
		fmt_4bpp_gray,	/* 4bpp grayscale */
		fmt_8bpp_gray,	/* 8bpp grayscale */
		fmt_16bpp,	/* 16bpp color */	
		fmt_32bpp,	/* 32bpp color (24 + alpha, ignored) */
	} image_format_t;

	/* Forward definition of "Pen", which lives in tdl_pen.h */
	class Pen;

	/*
	 * A point class. Glorified structure, direct member access
	 */
	class Point {
	public:
		coord_t x;
		coord_t y;

		Point(coord_t x, coord_t y) : x(x), y(y) {}
	};

	/*
	 * A rectangle class
	 */
	class Rect {
	public:
		Point m_top_left;
		Point m_bot_right;

		Rect(Point top_left, Point bot_right) :
			m_top_left(top_left), m_bot_right(bot_right) {}
		Rect(Point top_left, coord_t w, coord_t h) :
			m_top_left(top_left),
			m_bot_right(Point(top_left.x + w, top_left.y + h)) {}
		Rect(coord_t x, coord_t y, coord_t w, coord_t h) :
			m_top_left(Point(x, y)),
			m_bot_right(Point(x + w, y + h)) { }
	};

	/*
	 * Abstract "image" class
	 */
	class Image {
	public:
		/* Virtual: images (pixmaps, displays) are deleted through base
		 * class pointers
		 */
		virtual ~Image() {}

		/* C++ sucks ... keep this an unsigned int. The other options is
		 * to use a class and overload operators, what a pain ...
		 */
		enum {
			flag_none		= 0x00000000,
			flag_can_read		= 0x00000001, /* Image supports get_pixel() */
			flag_buffered_display	= 0x00000002, /* Image is a buferred display, need refresh()
							       * and won't tear during display */
		};
		typedef unsigned int img_flags_t;

		/* Accessors */
		inline coord_t get_width() const { return m_width; }
		inline coord_t get_height() const { return m_height; }
		inline image_format_t get_format() const { return m_format; }
		inline unsigned int get_bpp() const { return format_to_bpp(m_format); }
		inline img_flags_t get_flags() const { return m_flags; }

		/*
		 * "Bulk" Image drawing
		 */

		/* Clear image content */
		virtual void		clear();

		/* Draw image img into this image at x, y, replacing all pixels */
		virtual void		draw_image(const Image *src, coord_t x, coord_t y);
		inline void		draw_image(const Image *src, const Point &p)
			{ draw_image(src, p.x, p.y); }

		/* "Blend" image img into this image at x, y, replacing only non-background
		 * pixels
		 */
		virtual void		blend_image(const Image *src, coord_t x, coord_t y,
						    uint32_t bpix = 0);
		inline void		blend_image(const Image *src, const Point &p, uint32_t bpix = 0)
			{ blend_image(src, p.x, p.y, bpix); }


		/* Convert between pixel formats */
		static inline uint32_t	conv_pixel(uint32_t p,
						   image_format_t src_fmt,
						   image_format_t dst_fmt)
			{
				if (src_fmt == dst_fmt)
					return p;
				return _conv_pixel(p, src_fmt, dst_fmt);
			}

		/* Utilities */
		static inline unsigned int format_to_bpp(image_format_t format)
			{
				static unsigned int _fmt_to_bpp[] = { 1, 4, 8, 16, 32 };
				if (format < fmt_mono || format > fmt_32bpp)
					return 0;
				return _fmt_to_bpp[format];
			};

		/* Direct individual pixels access. There are used by the default blit
		 * functions and/or the default Pen. They may not exist for all Image
		 * subclasses (displays for example may not provide them), but such
		 * subclasses typically provide their own blit implementations and
		 * their own Pen. In some case set_pixel() is supported but not
		 * get_pixel().
		 *
		 * These expect a pixel in image native format. (A pen on the contrary
		 * always takes 32bpp pixel arguments and will convert accordingly).
		 */

		/* Normal bound-checked pixel access */
		uint32_t	get_pixel(coord_t x, coord_t y) const
			{
				if (x < 0 || x >= m_width || y < 0 || y >= m_height)
					return 0;
				return __get_pixel(x, y);
			}
		void		set_pixel(coord_t x, coord_t y, uint32_t p)
			{
				if (x < 0 || x >= m_width || y < 0 || y >= m_height)
					return;
				__set_pixel(x, y, p);
			}

		/* Obtain a Pen for this display. Some backends need custom pens
		 * if Zone is NULL< then the full image is assumed.
		 *
		 * Note: There is no guarantee of clipping inside the zone by the
		 * current implementation ... it may or may not happen.
		 */
		virtual Pen *		create_pen(uint32_t colour = 0xffffff,
						   coord_t cursor_x = 0, coord_t cursor_y = 0,
						   const Rect *zone = nullptr);
		Pen *			create_pen(const Point &cursor,
						   uint32_t colour = 0xffffff, const Rect *zone = nullptr)
			{ return create_pen(colour, cursor.x, cursor.y, zone); }

	protected:
		friend class Pen;

		/* Constructor */
		Image(coord_t width, coord_t height, image_format_t fmt,
		      img_flags_t flags = flag_none);
		Image() { }

		/* Clip a blit of src at (x, y) against this image.
		 *
		 * On return *x, *y is where to start in this image (never
		 * negative), *x0, *y0 where to start in src, and *w x *h the
		 * size of what is left to copy. Returns false if nothing is.
		 */
		bool			clip_blit(const Image *src, coord_t *x, coord_t *y,
						  coord_t *x0, coord_t *y0,
						  coord_t *w, coord_t *h) const;

		/* Slow individual pixel access. Note: Not always supported by displays */
		virtual uint32_t	__get_pixel(coord_t x, coord_t y) const = 0;

		/* Set a pixel value, format specific value. Note: Not always supported by displays */
		virtual void		__set_pixel(coord_t x, coord_t y, uint32_t p) = 0;

		/* Attributes */
		coord_t		m_width;
		coord_t		m_height;
		image_format_t	m_format;
		img_flags_t	m_flags;

	private:
		static uint32_t	_conv_pixel(uint32_t p,
					    image_format_t src_fmt,
					    image_format_t dst_fmt);
	};

	/*
	 * An image with memory backing store
	 */
	class Pixmap : public Image {
	public:
		/* Image methods */
		virtual void		clear();

		/* Allocate a pixmap with backing store. Will be freed when object is deleted */
		static  Pixmap *	alloc(coord_t width, coord_t height, image_format_t fmt);

		/* Create a pixmap mapping an existing piece of memory */
		static  Pixmap *	create(coord_t width, coord_t height, image_format_t fmt,
					       uint8_t *pixels, coord_t stride);

		/* Initiallize a pixmap in-place (for arrays) */
		void			init(coord_t width, coord_t height, image_format_t fmt,
					     uint8_t *pixels, coord_t stride);

		~Pixmap();

		// XXX TODO: Faster draw/blend implementations */
	protected:
		Pixmap(coord_t width, coord_t height, image_format_t format,
		       uint8_t *pixels, coord_t stride = 0);
		Pixmap() : m_pixels(nullptr), m_stride(0), m_auto_free(false) { };

		uint8_t *	m_pixels;
		coord_t		m_stride;	/* in pixels, not bytes */
		bool		m_auto_free;

	private:
		static  Pixmap *	__create(coord_t width, coord_t height, image_format_t fmt,
						 uint8_t *pixels, coord_t stride);
		void			__init();
	};

	template <image_format_t F> class _Pixmap : public Pixmap {
	public:
		_Pixmap(coord_t width, coord_t height, uint8_t *pixels = nullptr,
			coord_t stride = 0)
			: Pixmap(width, height, F, pixels, stride) { };
		_Pixmap() : Pixmap() { };

	protected:

		uint32_t		__get_pixel(coord_t x, coord_t y) const { return 0; };
		void			__set_pixel(coord_t x, coord_t y, uint32_t p) { };
	};

	typedef class _Pixmap<fmt_mono>		PixmapMono;
	typedef class _Pixmap<fmt_4bpp_gray>	Pixmap4BPPGray;
	typedef class _Pixmap<fmt_8bpp_gray>	Pixmap8BPPGray;
	typedef class _Pixmap<fmt_16bpp>	Pixmap16BPP;
	typedef class _Pixmap<fmt_32bpp>	Pixmap32BPP;

	/* The pixel accessors of each format live in tdl_image.cpp. They must
	 * be declared here: a file that uses one of the types above without
	 * seeing these would quietly generate the do-nothing versions from
	 * the template, and the linker would keep whichever it meets first.
	 */
#define TDL_DECLARE_PIXMAP_ACCESSORS(__type)						\
	template<> uint32_t __type::__get_pixel(coord_t x, coord_t y) const;		\
	template<> void __type::__set_pixel(coord_t x, coord_t y, uint32_t p);

	TDL_DECLARE_PIXMAP_ACCESSORS(PixmapMono)
	TDL_DECLARE_PIXMAP_ACCESSORS(Pixmap4BPPGray)
	TDL_DECLARE_PIXMAP_ACCESSORS(Pixmap8BPPGray)
	TDL_DECLARE_PIXMAP_ACCESSORS(Pixmap16BPP)
	TDL_DECLARE_PIXMAP_ACCESSORS(Pixmap32BPP)
#undef TDL_DECLARE_PIXMAP_ACCESSORS
};

#endif /* _TDL_IMAGE_H */
