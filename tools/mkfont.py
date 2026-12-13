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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--noto", type=Path, default=Path("/usr/share/fonts/noto"))
    parser.add_argument("--mono", type=Path, default=Path("/usr/share/fonts/TTF/DejaVuSansMono.ttf"))
    args = parser.parse_args()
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
