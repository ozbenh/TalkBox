#ifndef _TDL_TEXT_H
#define _TDL_TEXT_H

#include "tdl_image.h"
#include "tdl_pen.h"

/* Adafruit font def is included outside of the Tdl namespace */
#include "tdl_adafruit_font.h"

// XXX TODO: Currently only supports 8-bit chars and right-to-left horizontal text

namespace Tdl {

	/* A character is currently only 8-bits, we don't do unicode */
	typedef uint8_t fontchar_t;

	/* Glyph metrics */
	typedef struct {
		offset_t left_bearing;
		offset_t top_bearing;
		coord_t  advance;
	} glyph_abc_t;

	/*
	 * A font is a collection of glyphs
	 *
	 * Note: We don't do kerning or anything fancy like this, though we do variable
	 * width characters. Glyphs are pixmaps with per-char metrics. A font is a
	 * glyph provider with global metrics (ascent, descent, line spacing).
	 */
	class Glyph {
	public:
		inline const glyph_abc_t &get_metrics() const	{ return m_metrics; }
		inline const Pixmap * get_pixmap() const { return m_pixmap; }

	protected:
		friend class Font;
		Glyph(Pixmap *pix, glyph_abc_t metrics);
		Glyph() { };

		glyph_abc_t	m_metrics;
		Pixmap *        m_pixmap;
	};

	/* Abstract class */
	class Font {
	public:
		/* Return glyph or NULL */
		virtual const Glyph *get_glyph(fontchar_t chr) = 0;

		/* Note that not all fonts provide fine grained metrics, the Adafruit
		 * ones don't. The actual drawing code mostly relies on per-glyph
		 * data
		 */
		inline coord_t get_ascent() const	{ return m_ascent; }
		inline coord_t get_descent() const	{ return m_descent; }
		inline coord_t get_line_gap() const	{ return m_line_gap; }
		inline coord_t get_line_spacing() const	{ return m_line_spacing; }

		/* Return the width of string in this font, the sum of its
		 * characters' advances
		 */
		coord_t get_text_width(const char *string);

	protected:
		Font(coord_t ascent, coord_t descent, coord_t line_gap);
		Font(coord_t line_spacing);

		static Glyph *	alloc_glyphs(unsigned int count);
		static void	init_glyph(Glyph &g, Pixmap *pix, glyph_abc_t metrics);
		coord_t m_ascent;
		coord_t m_descent;
		coord_t m_line_gap;
		coord_t m_line_spacing;
	};

	/* A font instanciated from an AdaFruit monochrome font definition */
	class AdafruitFont : public Font {
	public:
		AdafruitFont(const GFXfont *font_data);
		~AdafruitFont();

		/* Return glyph or NULL */
		virtual const Glyph *get_glyph(fontchar_t chr);
	private:
		const GFXfont *	m_data;
		const Glyph *	m_glyphs;
		Pixmap *	m_pixmaps;
	};

	/* A pen that can draw text too */
	class Texter : public Pen {
	public:
		/* Note: cursor can be negative */
		Texter(Image *dest, Font *font, uint32_t colour = 0x00ffffff,
		       offset_t cursor_x = 0, offset_t cursor_y = 0);

		/* Change font */
		void set_font(Font *font);

		/* Draw text. Set tight_left to skip the left bearing on the first
		 * character (helps fit in tight displays)
		 */
		void write(const char *string);

		/* Inverted text: black on white instead of white on black. Each
		 * character's cell (its advance, from the font's ascent above the
		 * cursor to its descent below) is filled white and the glyph
		 * drawn black over it.
		 */
		void set_invert(bool invert) { m_invert = invert; }

	private:
		void write_inverted(const Pixmap *glyph, coord_t gx, coord_t gy,
				    coord_t advance);

		Font *m_font;
		bool m_invert;
	};
};

#endif /* _TDL_TEXT_H */
