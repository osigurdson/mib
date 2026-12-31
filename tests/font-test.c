#include "../src/tiny-font.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static void test_coverage(void)
{
	struct workspace *work = calloc(1, sizeof(*work));
	assert(work);
	work->width = 2;
	work->height = 1;
	/* A diagonal and the right boundary enclose 1/4 and 3/4 pixel. */
	edge(work, 0, 0, 2, 1);
	edge(work, 2, 1, 2, 0);
	uint8_t alpha[4];
	resolve(work, alpha);
	assert(alpha[0] == 64 && alpha[1] == 191);

	/* Reuse both spill cells as visible pixels in a wider glyph. */
	work->width = 4;
	resolve(work, alpha);
	for (int i = 0; i < 4; ++i)
		assert(alpha[i] == 0);
	free(work);
}

static void test_heights(struct tiny_font *font)
{
	assert(tiny_font_set_size(font, 14 * 64));
	const struct tiny_glyph *capital =
		tiny_font_glyph(font, 'H', TINY_REGULAR);
	const struct tiny_glyph *small =
		tiny_font_glyph(font, 'z', TINY_REGULAR);
	assert(capital && capital->top == 10);
	assert(small && small->top == 8);
	/* A flat stroke covers a full pixel at the very top. */
	assert(memchr(capital->alpha, 255, capital->width));
	assert(memchr(small->alpha, 255, small->width));

	float scale = 14.0f / u16(font_data + 4);
	struct fit fit = fit_of(font, 'x', scale);
	assert(fit_y(&fit, font->x_height) == small->top);
	assert(fit_y(&fit, font->capitals) == capital->top);
	assert(fit_y(&fit, -100) == -100 * scale);
	struct fit arrow = fit_of(font, 0x2190, scale);
	assert(fit_y(&arrow, font->capitals) == font->capitals * scale);
}

static int top_ink(const struct tiny_glyph *glyph)
{
	int ink = 0;
	for (int x = 0; x < glyph->width; x++)
		ink += glyph->alpha[x];
	return ink;
}

static void test_bold(void)
{
	struct tiny_font *font = tiny_font_open();
	assert(font);
	for (int scale = 1; scale <= 2; scale++) {
		assert(tiny_font_set_size(font, 14 * 64 * scale));
		const struct tiny_glyph *regular =
			tiny_font_glyph(font, 'H', TINY_REGULAR);
		const struct tiny_glyph *bold =
			tiny_font_glyph(font, 'H', TINY_BOLD);
		assert(regular && bold && regular != bold);
		assert(regular->top == bold->top &&
		       regular->height == bold->height);
		/* Two stems, each gaining 0.49 pixels at 14 px. */
		int extra = top_ink(bold) - top_ink(regular);
		assert(abs(extra - 250 * scale) <= 3);
		assert(tiny_font_glyph(font, 'H', TINY_REGULAR) == regular);
		assert(tiny_font_glyph(font, 'H', TINY_BOLD) == bold);
	}
	tiny_font_close(font);
}

static void test_italic(void)
{
	struct tiny_font *font = tiny_font_open();
	assert(font && tiny_font_set_size(font, 18 * 64));
	const struct tiny_glyph *upright =
		tiny_font_glyph(font, 'H', TINY_REGULAR);
	const struct tiny_glyph *italic =
		tiny_font_glyph(font, 'H', TINY_ITALIC);
	assert(upright && italic && italic != upright);
	assert(italic->top == upright->top &&
	       italic->height == upright->height);
	assert(italic->width > upright->width);
	/* A straight stem moves a fraction of a pixel on each row. */
	assert(memcmp(italic->alpha, italic->alpha + italic->width,
		      italic->width));
	assert(tiny_font_glyph(font, 'H', TINY_REGULAR) == upright);
	assert(tiny_font_glyph(font, 'H', TINY_ITALIC) == italic);
	const struct tiny_glyph *combined =
		tiny_font_glyph(font, 'H', TINY_ITALIC | TINY_BOLD);
	assert(combined && top_ink(combined) > top_ink(italic));
	tiny_font_close(font);
}

int main(void)
{
	test_coverage();
	test_bold();
	test_italic();
	assert(valid_font(font_data, sizeof(font_data)));
	for (size_t length = 0; length < sizeof(font_data); ++length)
		assert(!valid_font(font_data, length));
	unsigned char *broken = malloc(sizeof(font_data));
	assert(broken);
	const unsigned offsets[] = { 0, 14, 16, 20, HEADER_BYTES + 2 };
	for (unsigned i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
		memcpy(broken, font_data, sizeof(font_data));
		broken[offsets[i]] ^= 0xff;
		assert(!valid_font(broken, sizeof(font_data)));
	}
	memcpy(broken, font_data, sizeof(font_data));
	broken[4] = broken[5] = 0;
	assert(!valid_font(broken, sizeof(font_data)));
	memcpy(broken, font_data, sizeof(font_data));
	size_t outlines = HEADER_BYTES + u16(font_data + 14) * RECORD_BYTES;
	broken[outlines] = MAX_CONTOURS + 1;
	assert(!valid_font(broken, sizeof(font_data)));
	memcpy(broken, font_data, sizeof(font_data));
	size_t contours = u32(font_data + 20);
	/* Reject an unterminated command count in the first shared contour. */
	memset(broken + contours, 0x80, 3);
	assert(!valid_font(broken, sizeof(font_data)));
	free(broken);

	struct tiny_font *font = tiny_font_open();
	assert(font);
	assert(!tiny_font_set_size(font, 0));
	assert(!tiny_font_set_size(font, 128 * 64 + 1));
	/* Alternating heading/body sizes shares the same bounded cache. */
	assert(tiny_font_set_size(font, 18 * 64));
	const struct tiny_glyph *small =
		tiny_font_glyph(font, 'A', TINY_REGULAR);
	int small_width = small->width;
	assert(tiny_font_set_size(font, 36 * 64));
	const struct tiny_glyph *large =
		tiny_font_glyph(font, 'A', TINY_REGULAR);
	assert(large != small && large->width > small_width);
	assert(tiny_font_set_size(font, 18 * 64));
	assert(tiny_font_glyph(font, 'A', TINY_REGULAR) == small &&
	       font->count == 2);
	struct tiny_font_metrics measured = tiny_font_metrics_at(18 * 64);
	struct tiny_font_metrics current = tiny_font_metrics(font);
	assert(measured.advance == current.advance &&
	       measured.line_height == current.line_height);
	const unsigned sizes[] = { 64,	    12 * 64, 14 * 64,	   16 * 64,
				   18 * 64, 21 * 64, 22 * 64 + 32, 27 * 64,
				   36 * 64, 128 * 64 };
	for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
		assert(tiny_font_set_size(font, sizes[s]));
		for (unsigned style = 0; style <= (TINY_BOLD | TINY_ITALIC);
		     ++style) {
			for (unsigned i = 0; i < u16(font_data + 14); ++i) {
				uint32_t cp = u16(font_data + HEADER_BYTES +
						  i * RECORD_BYTES);
				const struct tiny_glyph *glyph =
					tiny_font_glyph(font, cp, style);
				if (!glyph)
					fprintf(stderr,
						"Failed U+%04X size %u\n", cp,
						sizes[s]);
				assert(glyph);
				assert(glyph->width <= MAX_DIMENSION &&
				       glyph->height <= MAX_DIMENSION);
				assert(font->used <= CACHE_BYTES &&
				       font->count <= CACHE_SLOTS);
				assert(tiny_font_glyph(font, cp, style) ==
				       glyph);
			}
		}
		tiny_font_end_frame(font);
		assert(!font->workspace);
	}
	assert(tiny_font_set_size(font, 27 * 64));
	const struct tiny_glyph *replacement =
		tiny_font_glyph(font, 0xfffd, TINY_REGULAR);
	assert(tiny_font_glyph(font, 0x1f600, TINY_REGULAR) == replacement);
	const struct tiny_glyph *o = tiny_font_glyph(font, 'O', TINY_REGULAR);
	assert(o && o->width > 4 && o->height > 4);
	assert(o->alpha[(o->height / 2) * o->width + o->width / 2] ==
	       0); /* A counter, not a solid polygon. */
	bool fractional = false;
	for (int i = 0; i < o->width * o->height; ++i)
		if (o->alpha[i] > 0 && o->alpha[i] < 255)
			fractional = true;
	assert(fractional);
	struct tiny_font_metrics metrics = tiny_font_metrics(font);
	assert(metrics.advance == 16 && metrics.ascender > 0 &&
	       metrics.descender < 0);
	test_heights(font);
	tiny_font_close(font);
	puts("TVF3 validation, all subset glyphs/sizes, cache bounds, winding, and antialiasing passed");
}
