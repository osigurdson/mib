#include "tiny-font.h"
#include <stddef.h>
#include <string.h>
#include "platform.h"
#include "font-data.h"

/* Deliberately fixed bounds: no per-glyph malloc, growing arrays, or font VM. */
#define CACHE_SLOTS 128
#define CACHE_BYTES (48 * 1024)
#define MAX_DIMENSION 256
#define MAX_COMMANDS 1024
#define MAX_CONTOURS 64
#define RECORD_BYTES 4
#define HEADER_BYTES 24

struct workspace {
	int width, height;
	float bolder; /* Extra stem width in pixels. */
	/* One cell per alpha byte plus two for right-edge spill per row. */
	float cells[CACHE_BYTES + 2 * MAX_DIMENSION];
};
struct entry {
	uint16_t codepoint, pixels64;
	uint8_t style;
	struct tiny_glyph glyph;
};
struct tiny_font {
	unsigned pixels64, count, used;
	int x_height, capitals; /* design units */
	struct workspace *workspace;
	struct entry entries[CACHE_SLOTS];
	uint8_t cache[CACHE_BYTES];
};

static unsigned u16(const unsigned char *p)
{
	return p[0] | (unsigned)p[1] << 8;
}
static int s16(const unsigned char *p)
{
	unsigned n = u16(p);
	return n < 32768 ? (int)n : (int)n - 65536;
}
static uint32_t u32(const unsigned char *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	       (uint32_t)p[3] << 24;
}
static int floor_int(float value)
{
	int n = (int)value;
	return n - (value < n);
}
static int ceil_int(float value)
{
	int n = (int)value;
	return n + (value > n);
}
static float absolute(float value)
{
	return value < 0 ? -value : value;
}

enum command { MOVE, LINE, CURVE, CLOSE, DONE, BAD };

/* Reads an outline, one command at a time. Its contours are shared: an accent is
 * stored once, and each letter that has it says where it starts. */
struct outline {
	const unsigned char *places, *contours, *commands, *points, *end;
	unsigned left, at, count;
	bool open;
	int x, y; /* the last point */
	int control_x, control_y; /* of a CURVE */
};

static bool varint(const unsigned char **p, const unsigned char *end,
		   uint32_t *value)
{
	*value = 0;
	for (int shift = 0; shift < 21; shift += 7) {
		if (*p == end)
			return false;
		unsigned byte = *(*p)++;
		*value |= (uint32_t)(byte & 127) << shift;
		if (byte < 128)
			return true;
	}
	return false;
}

static bool open_outline(struct outline *o, const unsigned char *data,
			 size_t size, size_t at)
{
	uint32_t left;
	*o = (struct outline){ .places = data + at,
			       .contours = data + u32(data + 20),
			       .end = data + size };
	if (!varint(&o->places, o->contours, &left) || left > MAX_CONTOURS)
		return false;
	o->left = left;
	return true;
}

static bool next_point(struct outline *o, const unsigned char **p,
		       const unsigned char *end)
{
	uint32_t x, y;
	if (!varint(p, end, &x) || !varint(p, end, &y))
		return false;
	o->x += x & 1 ? -(int)(x >> 1) - 1 : (int)(x >> 1);
	o->y += y & 1 ? -(int)(y >> 1) - 1 : (int)(y >> 1);
	return o->x >= -32768 && o->x <= 32767 && o->y >= -32768 &&
	       o->y <= 32767;
}

static bool next_contour(struct outline *o)
{
	uint32_t count;
	if (o->contours - o->places < 2)
		return false;
	size_t at = u16(o->places);
	o->places += 2;
	o->x = o->y = 0;
	if (!next_point(o, &o->places, o->contours) ||
	    at >= (size_t)(o->end - o->contours))
		return false;
	const unsigned char *p = o->contours + at;
	if (!varint(&p, o->end, &count) || count > MAX_COMMANDS ||
	    (count + 7) / 8 > (size_t)(o->end - p))
		return false;
	o->commands = p;
	o->points = p + (count + 7) / 8;
	o->at = 0;
	o->count = count;
	return true;
}

static enum command next_command(struct outline *o)
{
	if (!o->open) {
		if (!o->left)
			return DONE;
		o->left--;
		o->open = true;
		return next_contour(o) ? MOVE : BAD;
	}
	if (o->at == o->count) {
		o->open = false;
		return CLOSE;
	}
	bool curve = o->commands[o->at / 8] >> o->at % 8 & 1;
	o->at++;
	if (!next_point(o, &o->points, o->end))
		return BAD;
	if (!curve)
		return LINE;
	o->control_x = o->x;
	o->control_y = o->y;
	return next_point(o, &o->points, o->end) ? CURVE : BAD;
}

/* The font is generated, but check every record and outline before trusting it. */
static bool valid_font(const unsigned char *data, size_t size)
{
	if (size < HEADER_BYTES || memcmp(data, "TVF3", 4) || !u16(data + 4) ||
	    !u16(data + 6) || s16(data + 8) <= s16(data + 10) ||
	    !u16(data + 14) || u32(data + 16) != size || u32(data + 20) > size)
		return false;
	unsigned count = u16(data + 14);
	size_t outlines = HEADER_BYTES + (size_t)count * RECORD_BYTES;
	if (outlines > u32(data + 20))
		return false;
	size_t at = outlines;
	uint32_t previous = 0;
	for (unsigned i = 0; i < count; ++i) {
		const unsigned char *record =
			data + HEADER_BYTES + i * RECORD_BYTES;
		uint32_t cp = u16(record);
		struct outline o;
		/* One follows another, with nothing between them. */
		if (cp <= previous || (cp >= 0xd800 && cp <= 0xdfff) ||
		    u16(record + 2) != at - outlines ||
		    !open_outline(&o, data, size, at))
			return false;
		previous = cp;
		for (enum command c; (c = next_command(&o)) != DONE;)
			if (c == BAD)
				return false;
		at = (size_t)(o.places - data);
	}
	return at == u32(data + 20);
}

static int top_of(uint32_t cp);

struct tiny_font *tiny_font_open(void)
{
	if (!valid_font(font_data, sizeof(font_data)))
		return NULL;
	struct tiny_font *font = platform_allocate_zeroed(sizeof(*font));
	if (font) {
		font->x_height = top_of('x');
		font->capitals = top_of('H');
		if (font->x_height <= 0 || font->capitals <= font->x_height)
			font->x_height = font->capitals = 0;
	}
	return font;
}

void tiny_font_end_frame(struct tiny_font *font)
{
	if (font && font->workspace) {
		platform_release(font->workspace, sizeof(*font->workspace));
		font->workspace = NULL;
	}
}

void tiny_font_close(struct tiny_font *font)
{
	if (!font)
		return;
	tiny_font_end_frame(font);
	platform_release(font, sizeof(*font));
}

bool tiny_font_set_size(struct tiny_font *font, unsigned pixels64)
{
	if (!font || pixels64 < 64 || pixels64 > 128 * 64)
		return false;
	font->pixels64 = pixels64;
	return true;
}

struct tiny_font_metrics tiny_font_metrics_at(unsigned pixels64)
{
	float scale = (float)pixels64 / (64 * u16(font_data + 4));
	struct tiny_font_metrics metrics = {
		.advance = (int)(u16(font_data + 6) * scale + 0.5f),
		.ascender = ceil_int(s16(font_data + 8) * scale),
		.descender = floor_int(s16(font_data + 10) * scale),
		.line_height =
			ceil_int((s16(font_data + 8) - s16(font_data + 10) +
				  s16(font_data + 12)) *
				 scale),
	};
	if (metrics.advance < 1)
		metrics.advance = 1;
	if (metrics.line_height < 1)
		metrics.line_height = 1;
	return metrics;
}

struct tiny_font_metrics tiny_font_metrics(const struct tiny_font *font)
{
	return tiny_font_metrics_at(font->pixels64);
}

static const unsigned char *lookup(uint32_t cp)
{
	unsigned low = 0, high = u16(font_data + 14);
	while (low < high) {
		unsigned middle = low + (high - low) / 2;
		const unsigned char *record =
			font_data + HEADER_BYTES + middle * RECORD_BYTES;
		uint32_t value = u16(record);
		if (cp == value)
			return record;
		if (cp < value)
			high = middle;
		else
			low = middle + 1;
	}
	return NULL;
}

/* Add an edge's exact coverage. The glyph's box is around every point, so only
 * rounding can put one outside it. */
static void edge(struct workspace *work, float x0, float y0, float x1, float y1)
{
	if (y0 == y1)
		return;
	float sign = 1, slope = (x1 - x0) / (y1 - y0);
	if (y0 > y1) {
		float x = x0, y = y0;
		x0 = x1, y0 = y1, x1 = x, y1 = y;
		sign = -1;
	} else {
		/* In this TrueType font, downward edges bound the ink on the right. */
		x0 += work->bolder;
	}
	if (y0 < 0) {
		x0 -= y0 * slope;
		y0 = 0;
	}
	for (int row = (int)y0; row < work->height && row < y1; ++row) {
		float *cells = work->cells + (size_t)row * (work->width + 2);
		float bottom = y1 < row + 1 ? y1 : row + 1;
		float dy = bottom - y0, next = x0 + dy * slope;
		float a = x0 < next ? x0 : next, b = x0 < next ? next : x0;
		a = a < 0 ? 0 : a > work->width ? work->width : a;
		b = b < a ? a : b > work->width ? work->width : b;
		float d = dy * sign, before = 0;
		int first = (int)a, last = ceil_int(b);
		if (last <= first + 1) {
			float part = d * (first + 1 - (a + b) / 2);
			cells[first] += part;
			cells[first + 1] += d - part;
		} else {
			/* before: the area to the right of the edge, up to here. */
			float per = 1 / (b - a), sum = 0;
			for (int x = first; x < last; ++x) {
				float l = x > a ? x : a,
				      r = x + 1 < b ? x + 1 : b;
				float h = (r - l) * per;
				float area = sum + h * (x + 1 - (l + r) / 2);
				cells[x] += d * (area - before);
				before = area;
				sum += h;
			}
			cells[last] += d * (1 - before);
		}
		x0 = next;
		y0 = bottom;
	}
}

static void quadratic(struct workspace *work, float x0, float y0, float cx,
		      float cy, float x1, float y1)
{
	/* Halving the step quarters the deviation: at most 1/16 pixel. */
	float stray = absolute(x0 - 2 * cx + x1) + absolute(y0 - 2 * cy + y1);
	int n = 1;
	while (n < 64 && stray > 0.25f * n * n)
		++n;
	float x = x0, y = y0;
	for (int i = 1; i <= n; ++i) {
		float t = (float)i / n, s = 1 - t;
		float nx = s * s * x0 + 2 * s * t * cx + t * t * x1;
		float ny = s * s * y0 + 2 * s * t * cy + t * t * y1;
		edge(work, x, y, nx, ny);
		x = nx;
		y = ny;
	}
}

struct box {
	int left, bottom, right, top;
};

static void include(struct box *b, int x, int y)
{
	b->left = x < b->left ? x : b->left;
	b->right = x > b->right ? x : b->right;
	b->bottom = y < b->bottom ? y : b->bottom;
	b->top = y > b->top ? y : b->top;
}

/* Around every point, so also around the curves. */
static struct box bounds_of(struct outline o)
{
	struct box b = { 32767, 32767, -32768, -32768 };
	for (enum command c; (c = next_command(&o)) != DONE;) {
		if (c == CURVE)
			include(&b, o.control_x, o.control_y);
		if (c != CLOSE)
			include(&b, o.x, o.y);
	}
	return b.left <= b.right ? b : (struct box){ 0 };
}

static bool outline_of(struct outline *outline, const unsigned char *record)
{
	size_t outlines =
		HEADER_BYTES + (size_t)u16(font_data + 14) * RECORD_BYTES;
	return open_outline(outline, font_data, sizeof(font_data),
			    outlines + u16(record + 2));
}

static int top_of(uint32_t cp)
{
	const unsigned char *record = lookup(cp);
	struct outline outline;
	return record && outline_of(&outline, record) ? bounds_of(outline).top :
							0;
}

/* From font units to pixels. Going up, small letters and capitals are stretched
 * a little to end on a whole pixel, so that their tops are sharp. */
struct fit {
	float scale, slant;
	int x_height, capitals; /* in font units, or 0 to leave it alone */
	int x_pixels, capital_pixels;
};

static struct fit fit_of(const struct tiny_font *font, uint32_t cp, float scale)
{
	struct fit fit = { .scale = scale };
	/* Arrows, box drawing and icons keep their shape. */
	if (cp < 0x2190) {
		fit.x_height = font->x_height;
		fit.capitals = font->capitals;
		fit.x_pixels = (int)(fit.x_height * scale + 0.5f);
		fit.capital_pixels = (int)(fit.capitals * scale + 0.5f);
		/* At very small sizes the two tops may round to the same row. */
		if (fit.capital_pixels == fit.x_pixels)
			fit.x_height = 0;
	}
	return fit;
}

static float fit_y(const struct fit *fit, int y)
{
	if (y <= 0 || !fit->x_height)
		return y * fit->scale;
	if (y <= fit->x_height)
		return (float)(y * fit->x_pixels) / fit->x_height;
	if (y <= fit->capitals)
		return fit->x_pixels +
		       (float)((y - fit->x_height) *
			       (fit->capital_pixels - fit->x_pixels)) /
			       (fit->capitals - fit->x_height);
	return fit->capital_pixels + (y - fit->capitals) * fit->scale;
}

static void flatten(struct outline o, struct workspace *work,
		    const struct fit *fit, int left, int top)
{
	float x = 0, y = 0, start_x = 0, start_y = 0;
	for (enum command c; (c = next_command(&o)) != DONE;) {
		float px = start_x, py = start_y;
		if (c != CLOSE) {
			float height = fit_y(fit, o.y);
			px = o.x * fit->scale + height * fit->slant - left;
			py = top - height;
		}
		if (c == MOVE) {
			start_x = px;
			start_y = py;
		} else if (c == CURVE) {
			float height = fit_y(fit, o.control_y);
			float cx =
				o.control_x * fit->scale + height * fit->slant;
			quadratic(work, x, y, cx - left, top - height, px, py);
		} else {
			edge(work, x, y, px, py);
		}
		x = px;
		y = py;
	}
}

static void resolve(struct workspace *work, uint8_t *alpha)
{
	float *cells = work->cells;
	for (int row = 0; row < work->height; ++row) {
		float sum = 0;
		for (int x = 0; x < work->width; ++x) {
			sum += *cells;
			*cells++ = 0;
			float cover = absolute(sum);
			*alpha++ =
				(uint8_t)((cover < 1 ? cover : 1) * 255 + 0.5f);
		}
		cells[0] = cells[1] = 0;
		cells += 2;
	}
}

const struct tiny_glyph *tiny_font_glyph(struct tiny_font *font, uint32_t cp,
					 unsigned style)
{
	if (!font || !font->pixels64)
		return NULL;
	const unsigned char *record = lookup(cp);
	if (!record)
		record = lookup(0xfffd);
	if (!record)
		return NULL;
	cp = u16(record);
	for (unsigned i = 0; i < font->count; ++i)
		if (font->entries[i].codepoint == cp &&
		    font->entries[i].pixels64 == font->pixels64 &&
		    font->entries[i].style == style)
			return &font->entries[i].glyph;
	float scale = (float)font->pixels64 / (64 * u16(font_data + 4));
	struct outline outline;
	if (!outline_of(&outline, record))
		return NULL;
	struct box box = bounds_of(outline);
	struct fit fit = fit_of(font, cp, scale);
	fit.slant = style & TINY_ITALIC ? 0.25f : 0;
	/* Shear around the baseline, including descenders to the left. */
	float bottom = fit_y(&fit, box.bottom), upper = fit_y(&fit, box.top);
	int left = floor_int(box.left * scale + bottom * fit.slant);
	int top = ceil_int(upper);
	/* JetBrains Mono Bold adds about 3.5% of an em to a stem. */
	float bolder = style & TINY_BOLD ? font->pixels64 * (0.035f / 64) : 0;
	int width =
		ceil_int(box.right * scale + upper * fit.slant + bolder) - left;
	int height = top - floor_int(bottom);
	if (width < 0 || height < 0 || width > MAX_DIMENSION ||
	    height > MAX_DIMENSION)
		return NULL;
	unsigned bytes = (unsigned)(width * height);
	if (bytes > CACHE_BYTES)
		return NULL;
	if (font->count == CACHE_SLOTS || bytes > CACHE_BYTES - font->used)
		font->count = font->used =
			0; /* Simple bounded arena: flush, never grow. */
	uint8_t *alpha = font->cache + font->used;
	if (bytes) {
		if (!font->workspace) {
			void *p = platform_allocate_zeroed(
				sizeof(*font->workspace));
			if (!p)
				return NULL;
			font->workspace = p;
		}
		font->workspace->width = width;
		font->workspace->height = height;
		font->workspace->bolder = bolder;
		flatten(outline, font->workspace, &fit, left, top);
		resolve(font->workspace, alpha);
	}
	struct entry *entry = &font->entries[font->count++];
	*entry = (struct entry){
		cp, font->pixels64, style, { width, height, left, top, alpha }
	};
	font->used += bytes;
	return &entry->glyph;
}
