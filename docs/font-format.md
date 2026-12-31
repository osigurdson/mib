# mib font format (TVF3)

TVF3 is a deliberately restricted, little-endian outline subset. The 29,227-byte
bundled file contains 529 glyphs from one static JetBrains Mono Nerd Font Mono
Regular TTF: ASCII, the Latin, Greek and Cyrillic letters of European languages,
punctuation, and a few symbols and icons. It is embedded as read-only bytes in `mib`; the runtime never
opens the TTF or any system font. The regenerated derivative is named **Mib Mono
Subset**, with upstream copyright and licensing retained in `fonts/`.

## Build-time conversion

`tools/subset-font.py` uses FontTools to read a static TTF/OTF, resolve composite
transforms and implied on-curve points, and retain only explicit codepoint
mappings, monospace advance, vertical metrics, and outlines. Cubic CFF segments
are converted to quadratics with at most 0.5 design-unit approximation error.
Coordinates are rounded to signed 16-bit design units. Variable fonts and
non-monospace selected glyphs are rejected. No hints, layout, kerning, color,
variation, or original font tables survive the conversion.

`make subset-font` regenerates the binary and its JSON manifest from the bundled
TTF; this requires the build-time-only Python `fonttools` package. Normal builds
use the checked-in TVF3 file and only Python's standard library to embed it.
There are no downloads or font-library build steps.

The manifest records the source family/version, SHA-256, units per em, advance,
source glyph names, and exact codepoint list. Regeneration is byte-for-byte
deterministic. The original TTF is 2,573,248 bytes and is only a source asset;
it is not linked into or needed by the executable.

## Binary layout

Offsets count bytes. Fixed-width integers are little-endian.

| Header offset | Type | Meaning |
| --- | --- | --- |
| 0 | 4 bytes | `TVF3` signature/version |
| 4 | u16 | Units per em (1000) |
| 6 | u16 | Monospace advance (600) |
| 8, 10, 12 | three i16 | Ascender, descender, line gap (1020, -300, 0) |
| 14 | u16 | Glyph count |
| 16 | u32 | Total byte length |
| 20 | u32 | Absolute offset of the shared contour data |

The records start at byte 24. Each holds a u16 Unicode code point and a u16
outline offset relative to the end of the record table. Code points are
strictly increasing, from U+0001 through U+FFFF, excluding surrogates.

Outlines follow the records in order. Each begins with a variable-length
contour count (at most 64). Each placement gives a u16 offset relative to
the shared contour data and a signed starting point (x, y). This lets
letters share a base shape or accent at different positions.

Each shared contour starts with a variable-length command count (at most
1,024), then one bit per command, low bit first, padded to a whole byte.
A zero bit means a line endpoint. A one bit means a quadratic control point
and endpoint. Points follow the bit array as signed (x, y) deltas from the
preceding point, including control points. The contour closes automatically.

Counts and coordinates use up to three bytes, seven bits per byte, least
significant group first. The high bit signals another byte. Signed values
use zigzag encoding, mapping 0, −1, 1, −2 to 0, 1, 2, 3.

Opening the font checks table boundaries, sorted mappings, placements,
commands and the signed 16-bit range of decoded coordinates. The renderer
computes bounds from endpoints and control points on each cache miss.

## Runtime rasterization and bounds

The renderer accepts physical em sizes in 26.6 pixel units, from 1 through 128
pixels. For example, 18 logical pixels at 125% becomes **22.5 physical pixels**.
The cache keys glyphs by code point, physical size, weight and slant. Each size is
rasterized from the outline. Monospace advance rounds to the nearest
physical pixel for every cell; baseline and line height come from the vertical
metrics. This preserves the editor's integer-cell layout and `paint` API.

At startup the renderer measures the tops of `x` and `H`. At each size it
rounds those heights to the nearest pixel, interpolating vertically from
the baseline to the x-height and from there to the capital height. Points
above the capitals move with them. Descenders, horizontal positions and
spacing stay unchanged. If both heights round to the same row, the renderer
keeps the original scale. Arrows, box drawing and icons skip this adjustment.

Bold extends the right edge of each stem by 3.5% of the physical em size.
The renderer draws the resulting bitmap once at the regular cell advance.

Italics move each outline point and quadratic control point to the right
by a quarter of its fitted height above the baseline. Descenders move left.
The bitmap bounds include both shifts. The cell advance stays the same.

Quadratics are split into up to 64 segments targeting a maximum midpoint
deviation of 1/16 physical pixel. Each segment contributes signed area to
the pixels it crosses. A running sum along each row gives coverage, which
is rounded to 8-bit alpha. There is no LCD/subpixel rendering.
All glyphs share the same pixel-grid origin and baseline.

Allocations are bounded and independent of document length:

- A 48 KiB alpha arena and 128 metadata entries; a full arena or table flushes
  the cache, without growing it. Headings and body text share the cache.
- A temporary workspace of about 194 KiB for coverage cells, allocated
  as dedicated pages on the first nonempty cache miss and released after the frame
  (`mmap`/`munmap` on Linux, `VirtualAlloc`/`VirtualFree` on Windows).
- At most 256×256 bitmap dimensions, additionally limited by the alpha arena.
  Every bundled glyph is tested through the maximum supported pixel size.
- No per-glyph malloc, unbounded recursion, persistent raster scratch space,
  or system-font discovery.

Cached bitmap pointers last until a cache flush or font close.
The editor consumes them immediately. Unknown codepoints map to the bundled
U+FFFD replacement glyph. This changes display only; file bytes are preserved.

## Supported codepoints

- U+0020–U+007E: ASCII, including normal code punctuation.
- U+00A0, U+00B0, U+00B7, U+00D7.
- U+2010, U+2013, U+2014; U+2018–U+201F; U+2022, U+2026, U+2032, U+2033.
- U+2190–U+2193: arrows.
- U+2500, U+2502, U+250C, U+2510, U+2514, U+2518: selected box drawing.
- U+E0B0, U+E0B2: Powerline dividers.
- U+F00C check, U+F040 pencil, U+F071 warning, U+F07B folder, U+F0C7 save,
  U+F111 circle, U+F15B file: explicit Nerd Font UI glyphs.
- U+FFFD: replacement glyph.

Other Nerd Font PUA ranges, nonlisted Latin accents, Greek, Cyrillic, CJK,
emoji, combining marks, wide cells, bidirectional layout, ligatures, fallback
fonts, arbitrary system fonts, and variable/color fonts are unsupported.
Tabs/newlines are handled by the editor, not as font glyphs.
