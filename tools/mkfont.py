"""Bake cropped, baseline-relative 8-bit coverage masks into a little-endian atlas."""
import argparse
from pathlib import Path
import struct
from PIL import Image, ImageFont

CODEPOINTS = list(range(32, 127)) + list(range(160, 256)) + sorted(map(ord, "ğĞıİşŞ"))


def bitmap(font, char):
    mask, origin = font.getmask2(char, mode="L", anchor="ls")
    return Image.frombytes("L", mask.size, bytes(mask)), origin


def semibold(medium, bold, char):
    # The supplied static family has weights 500 and 700. Blend baseline-aligned
    # coverage at the same point size to get the intermediate title weight.
    a, (ax, ay) = bitmap(medium, char)
    b, (bx, by) = bitmap(bold, char)
    x, y = min(ax, bx), min(ay, by)
    size = max(ax + a.width, bx + b.width) - x, max(ay + a.height, by + b.height) - y
    layers = [Image.new("L", size) for _ in range(2)]
    layers[0].paste(a, (ax - x, ay - y))
    layers[1].paste(b, (bx - x, by - y))
    return Image.blend(*layers, .5), (x, y)


# Faces and sizes of the browser atlas (web.pzf). Italics stop at 20 px: larger italic text is rare.
WEB_CODEPOINTS = (list(range(32, 127)) + list(range(160, 256)) + sorted(map(ord, "ğĞıİşŞ")) +
                  [0x2013, 0x2014, 0x2018, 0x2019, 0x201A, 0x201C, 0x201D, 0x201E, 0x2020, 0x2022,
                   0x2026, 0x2030, 0x2039, 0x203A, 0x20AC, 0x2122, 0x2212])
WEB_FACES = (  # face id (see user/ufuk/webfont.h), file, sizes
    (0, "NotoSans-Regular.ttf", (12, 14, 16, 18, 20, 24, 32)),
    (1, "NotoSans-Bold.ttf", (12, 14, 16, 18, 20, 24, 32)),
    (2, "NotoSans-Italic.ttf", (12, 14, 16, 18, 20)),
    (3, "NotoSans-BoldItalic.ttf", (12, 14, 16, 18, 20)),
    (4, None, (12, 14, 16, 18)),
)


def web_atlas(args):
    """PZW2: header, code point table, font table, glyph records, then the masks. Nothing is compressed:
    the browser maps the file and shares its pages with every other browser process, which costs less
    memory than a private decompressed copy.

    Glyph record: u32 mask offset, i8 left, i8 top, u8 width, u8 height, u16 advance in 1/16 px."""
    records, masks, fonts = bytearray(), bytearray(), bytearray()
    count = 0
    for face, name, sizes in WEB_FACES:
        path = args.mono if name is None else args.noto / name
        for size in sizes:
            font = ImageFont.truetype(str(path), size)
            ascent, descent = font.getmetrics()
            fonts.extend(struct.pack("<BBBB", face, size, ascent, descent))
            count += 1
            for cp in WEB_CODEPOINTS:
                char = chr(cp)
                mask, (x, y) = bitmap(font, char)
                box = mask.getbbox()
                pixels = mask.crop(box) if box else None
                width, height = pixels.size if pixels else (0, 0)
                records.extend(struct.pack("<IbbBBH", len(masks), x + (box[0] if box else 0),
                                           y + (box[1] if box else 0), width, height,
                                           round(font.getlength(char) * 16)))
                if pixels:
                    # 16 coverage levels look the same at these sizes.
                    masks.extend(bytes(min(255, (v + 8) // 17 * 17) for v in pixels.tobytes()))
    header = struct.pack("<4sIII", b"PZW2", count, len(WEB_CODEPOINTS), len(masks))
    table = struct.pack(f"<{len(WEB_CODEPOINTS)}I", *WEB_CODEPOINTS)
    args.web.parent.mkdir(parents=True, exist_ok=True)
    args.web.write_bytes(header + table + bytes(fonts) + records + masks)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, nargs="?")
    parser.add_argument("--web", type=Path, help="write the browser atlas (web.pzf) instead")
    parser.add_argument("--noto", type=Path, default=Path("/usr/share/fonts/noto"))
    parser.add_argument("--mono", type=Path, default=Path("/usr/share/fonts/TTF/DejaVuSansMono.ttf"))
    args = parser.parse_args()
    if args.web:
        web_atlas(args)
        return
    records, masks = bytearray(), bytearray()
    for weight, size in (("Regular", 13), ("Regular", 16), ("Medium", 15),
                         ("Bold", 15), ("Bold", 20), ("Mono", 15)):
        path = args.mono if weight == "Mono" else args.noto / f"NotoSans-{weight}.ttf"
        font = ImageFont.truetype(str(path), size)
        bold = ImageFont.truetype(str(args.noto / "NotoSans-Bold.ttf"), size) if weight == "Medium" else None
        for cp in CODEPOINTS:
            char = chr(cp)
            mask, (x, y) = semibold(font, bold, char) if bold else bitmap(font, char)
            advance = (font.getlength(char) + bold.getlength(char)) / 2 if bold else font.getlength(char)
            box = mask.getbbox()
            pixels = mask.crop(box) if box else None
            width, height = pixels.size if pixels else (0, 0)
            records.extend(struct.pack("<IbbBBB", len(masks), x + (box[0] if box else 0),
                                       y + (box[1] if box else 0), width, height,
                                       round(advance)))
            if pixels:
                masks.extend(pixels.tobytes())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(b"PZF1" + records + masks)


if __name__ == "__main__":
    main()
