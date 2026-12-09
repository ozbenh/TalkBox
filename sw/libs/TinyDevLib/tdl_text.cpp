#include "tdl_text.h"

using namespace Tdl;

Tdl::Glyph::Glyph(Pixmap *pix, glyph_abc_t metrics)
	: m_pixmap(pix), m_metrics(metrics)
{
}

Tdl::Font::Font(coord_t ascent, coord_t descent, coord_t line_gap)
	: m_ascent(ascent), m_descent(descent), m_line_gap(line_gap)
{
	m_line_spacing = ascent + descent + line_gap;
}

Tdl::Font::Font(coord_t line_spacing)
	: m_ascent(0), m_descent(0), m_line_gap(0), m_line_spacing(line_spacing)
{
}

/* Skip the characters the font has no glyph for, as Texter::write() does */
Tdl::coord_t Tdl::Font::get_text_width(const char *string)
{
	coord_t w = 0;
	uint8_t c;

	while ((c = *(string++))) {
		const Glyph *g = get_glyph(c);

		if (g)
			w += g->get_metrics().advance;
	}
	return w;
}

inline Glyph * Tdl::Font::alloc_glyphs(unsigned int count)
{
	return new Glyph[count];
}

inline void Tdl::Font::init_glyph(Glyph &g, Pixmap *pix, glyph_abc_t metrics)
{
	g = Glyph(pix, metrics);
}

/* A font instanciated from an AdaFruit monochrome font definition */
// XXX FIXME. Adafruit Fonts store descent info as yOffset in each
// glyph
Tdl::AdafruitFont::AdafruitFont(const GFXfont *font_data)
	: Font(font_data->yAdvance), m_data(font_data)
{
	unsigned int i, count;
	Glyph * mutable_glyphs;
	Pixmap * pixmaps;
	int max_asc = 0;

	count = font_data->last - font_data->first + 1;
	m_glyphs = mutable_glyphs = alloc_glyphs(count);
	m_pixmaps = new PixmapMono[count];
	for (i = 0; i < count; i++) {
		GFXglyph *ag = &font_data->glyph[i];
		glyph_abc_t m;
		if ((-ag->yOffset) > max_asc)
			max_asc = -ag->yOffset;
		m.left_bearing = ag->xOffset;
		m.top_bearing = 1 - ag->yOffset;
		m.advance = ag->xAdvance;
		m_pixmaps[i].init(ag->width, ag->height, fmt_mono,
				  font_data->bitmap + ag->bitmapOffset, ag->width);
		init_glyph(mutable_glyphs[i], &m_pixmaps[i], m);
	}
	if (max_asc > 0) {
		m_ascent = max_asc;
		m_descent = m_line_spacing - max_asc;
	}
}

Tdl::AdafruitFont::~AdafruitFont()
{
	delete [] m_glyphs;
	delete [] m_pixmaps;
}

/* Return glyph or NULL */
const Glyph * Tdl::AdafruitFont::get_glyph(fontchar_t chr)
{
	unsigned int idx;

	if (chr < m_data->first || chr > m_data->last)
		return nullptr;

	return &m_glyphs[chr - m_data->first];
}

Tdl::Texter::Texter(Image *dest, Font *font, uint32_t colour,
		    offset_t cursor_x, offset_t cursor_y)
	: Pen(dest, colour, cursor_x, cursor_y), m_font(font), m_invert(false)
{
}

void Tdl::Texter::set_font(Font *font)
{
	m_font = font;
}

/* The cell in white, then the glyph's pixels in black */
void Tdl::Texter::write_inverted(const Pixmap *glyph, coord_t gx, coord_t gy,
				 coord_t advance)
{
	image_format_t fmt = m_dest->get_format();
	uint32_t saved = m_conv_colour;

	/* fill_rect() draws in the pen's colour */
	m_conv_colour = Image::conv_pixel(1, fmt_mono, fmt);
	fill_rect(m_curs_x, m_curs_y - m_font->get_ascent(), advance,
		  m_font->get_ascent() + m_font->get_descent());
	m_conv_colour = saved;

	uint32_t black = Image::conv_pixel(0, fmt_mono, fmt);
	for (coord_t y = 0; y < glyph->get_height(); y++)
		for (coord_t x = 0; x < glyph->get_width(); x++)
			if (glyph->get_pixel(x, y))
				m_dest->set_pixel(gx + x, gy + y, black);
}

void Tdl::Texter::write(const char *string)
{
	uint8_t c;

	if (!m_font)
		return;
	while (c = *(string++)) {
		const Tdl::Glyph *g = m_font->get_glyph(c);
		if (!g)
			continue;
		const glyph_abc_t &m = g->get_metrics();
		coord_t gx = m_curs_x + m.left_bearing;
		coord_t gy = m_curs_y - m.top_bearing + 1;
		if (m_invert)
			write_inverted(g->get_pixmap(), gx, gy, m.advance);
		else
			m_dest->blend_image(g->get_pixmap(), gx, gy);
		m_curs_x += m.advance;
	}
}
