"""Extract one static, monospace TTF/OTF into TVF3 (no runtime font libraries)."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
from fontTools.ttLib import TTFont
from fontTools.pens.basePen import BasePen
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.recordingPen import DecomposingRecordingPen

# This list is the supported character contract, not all of the Nerd Font PUA.
CODEPOINTS = sorted(set(range(0x20, 0x7F)) | {
    # European alphabets. Ranges skip what JetBrains Mono lacks: the Dutch Ĳ ĳ
    # ligature, archaic Greek and the rare accented Cyrillic Ѐ Ѝ ѐ ѝ.
    *range(0xA0, 0x100),  # Latin-1: Western European
    *range(0x100, 0x132), *range(0x134, 0x180),  # Latin Extended-A: Central, Baltic, Turkish
    *range(0x218, 0x21C),  # Romanian ș ț
    *range(0x384, 0x38B), 0x38C, *range(0x38E, 0x3A2), *range(0x3A3, 0x3CF),  # Greek
    *range(0x401, 0x40D), *range(0x40E, 0x450), *range(0x451, 0x45D),
    0x45E, 0x45F, 0x490, 0x491,  # Cyrillic: Russian, Ukrainian, Belarusian, Bulgarian, Serbian, Macedonian
    0x1E9E, 0x2039, 0x203A, 0x20AC, 0x20B4, 0x20BD, 0x2116,  # ẞ ‹ › € ₴ ₽ №
    0x2010, 0x2013, 0x2014, *range(0x2018, 0x2020), 0x2022, 0x2026, 0x2032, 0x2033,
    *range(0x2190, 0x2194), 0x2500, 0x2502, 0x250C, 0x2510, 0x2514, 0x2518,
    0xE0B0, 0xE0B2, 0xF00C, 0xF040, 0xF071, 0xF07B, 0xF0C7, 0xF111, 0xF15B, 0xFFFD,
})

MAX_COMMANDS = 1024
MAX_CONTOURS = 64


def varint(value):
    out = bytearray()
    while value > 127:
        out.append(value & 127 | 128)
        value >>= 7
    out.append(value)
    return out


def signed(*values):
    return b"".join(varint(2 * n if n >= 0 else -2 * n - 1) for n in values)


class OutlinePen(BasePen):
    """BasePen resolves components and implied TrueType on-curve points."""

    def __init__(self, glyphs):
        super().__init__(glyphs)
        self.contours = []  # each its first point, commands and points

    def emit(self, command, *points):
        _, commands, packed = self.contours[-1]
        commands.append(command)
        for point in points:
            point = self.rounded(point)
            packed += signed(point[0] - self.at[0], point[1] - self.at[1])
            self.at = point

    def rounded(self, point):
        point = tuple(map(round, point))
        if any(not -32768 <= n <= 32767 for n in point):
            raise SystemExit("an outline goes past 16 bits")
        return point

    def _moveTo(self, p):
        self.at = self.rounded(p)
        self.contours.append((self.at, [], bytearray()))

    def _lineTo(self, p): self.emit(0, p)
    def _qCurveToOne(self, control, end): self.emit(1, control, end)
    def _curveToOne(self, *points): raise SystemExit("a cubic curve wasn't converted")
    def _closePath(self): pass
    def _endPath(self): raise SystemExit("open contours aren't supported")


contours, places = bytearray(), {}


def place(commands, points):
    """Where a contour is among the contours, adding it if it is new."""
    packed = bytearray((len(commands) + 7) // 8)
    for i, command in enumerate(commands):
        packed[i // 8] |= command << i % 8
    data = bytes(varint(len(commands)) + packed + points)
    if data not in places:
        places[data] = len(contours)
        contours.extend(data)
    return places[data]


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path)
parser.add_argument("output", type=Path)
args = parser.parse_args()
source, output = args.source, args.output
font = TTFont(source, recalcBBoxes=False, recalcTimestamp=False)
if "fvar" in font:
    raise SystemExit("variable fonts aren't supported; use a static one")
glyphs, cmap = font.getGlyphSet(), font.getBestCmap()
advance = font["hmtx"][cmap[ord("M")]][0]
records, outlines, manifest = bytearray(), bytearray(), []
for character in CODEPOINTS:
    if character not in cmap:
        raise SystemExit(f"{source} has no U+{character:04X}")
    name = cmap[character]
    if font["hmtx"][name][0] != advance:
        raise SystemExit(f"U+{character:04X} isn't as wide as the others")
    # TrueType curves pass through unchanged. OTF's are converted, to within half a unit.
    recording, pen = DecomposingRecordingPen(glyphs), OutlinePen(glyphs)
    glyphs[name].draw(recording)
    recording.replay(Cu2QuPen(pen, max_err=0.5, all_quadratic=True))
    if len(pen.contours) > MAX_CONTOURS or \
            any(len(commands) > MAX_COMMANDS for _, commands, _ in pen.contours):
        raise SystemExit(f"U+{character:04X} is too complex")
    records += struct.pack("<HH", character, len(outlines))
    outlines += varint(len(pen.contours))
    for start, commands, points in pen.contours:
        outlines += struct.pack("<H", place(commands, points)) + signed(*start)
    manifest.append({"codepoint": f"U+{character:04X}", "source_glyph": name,
                     "commands": sum(len(c) + 2 for _, c, _ in pen.contours)})
start = 24 + len(records) + len(outlines)
size = start + len(contours)
line = font["hhea"]
header = struct.pack("<4sHHhhhHII", b"TVF3", font["head"].unitsPerEm, advance, line.ascent,
                     line.descent, line.lineGap, len(CODEPOINTS), size, start)
output.write_bytes(header + records + outlines + contours)
output.with_suffix(".json").write_text(json.dumps({
    "family": "Mib Mono Subset",  # a changed font needs its own name; the OFL still applies
    "source_family": font["name"].getDebugName(1),
    "source_version": font["name"].getDebugName(5),
    "source_sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
    "units_per_em": font["head"].unitsPerEm,
    "advance": advance,
    "glyphs": manifest,
}, indent=2) + "\n")
print(f"{output}: {len(CODEPOINTS)} characters, {size} bytes")
