#!/usr/bin/env python3
"""Packs a directory into Prizma's initrd: a standard USTAR archive in which every file's data
starts on a 4 KiB page boundary. The kernel can then map initrd pages straight into programs
(code, fonts) instead of copying them. The gaps are filled with entries of an unknown type
('P'), which tar readers (and the kernel) skip.

Usage: mkinitrd.py <directory> <output.tar>"""
import os
import sys

BLOCK, PAGE = 512, 4096


def header(name, size, typeflag, mode):
    prefix = ""
    raw = name.encode()
    if len(raw) > 100:   # split at a slash: prefix (155) + name (100)
        cut = name.rfind("/", 0, len(name) - 1)
        while cut > 0 and (len(name[:cut].encode()) > 155 or len(name[cut + 1:].encode()) > 100):
            cut = name.rfind("/", 0, cut)
        if cut <= 0:
            sys.exit(f"name too long for USTAR: {name}")
        prefix, name = name[:cut], name[cut + 1:]
    h = bytearray(BLOCK)
    h[0:100] = name.encode().ljust(100, b"\0")
    h[100:108] = b"%07o\0" % mode
    h[108:116] = b"0000000\0"
    h[116:124] = b"0000000\0"
    h[124:136] = b"%011o\0" % size
    h[136:148] = b"00000000000\0"
    h[148:156] = b" " * 8
    h[156] = ord(typeflag)
    h[257:263] = b"ustar\0"
    h[263:265] = b"00"
    h[345:500] = prefix.encode().ljust(155, b"\0")
    h[148:156] = b"%06o\0 " % sum(h)
    return bytes(h)


def main():
    root, out = sys.argv[1], sys.argv[2]
    data = bytearray()
    entries = []
    for dirpath, dirs, files in os.walk(root):
        dirs.sort()
        rel = os.path.relpath(dirpath, root)
        if rel != ".":
            entries.append(("./" + rel + "/", None))
        for f in sorted(files):
            entries.append(("./" + os.path.normpath(os.path.join(rel, f)), os.path.join(dirpath, f)))
    for name, path in entries:
        if path is None:
            data += header(name, 0, "5", 0o755)
            continue
        content = open(path, "rb").read()
        # The file's data must begin on a page: pad so that its header ends exactly there.
        gap = (PAGE - (len(data) + BLOCK) % PAGE) % PAGE
        if gap:
            pad = gap - BLOCK if gap >= BLOCK else gap + PAGE - BLOCK
            data += header("./.pad", pad, "P", 0o644) + bytes(pad)
        data += header(name, len(content), "0", 0o755 if "/Programlar/" in name else 0o644)
        data += content + bytes(-len(content) % BLOCK)
    data += bytes(2 * BLOCK)
    with open(out, "wb") as f:
        f.write(data)


if __name__ == "__main__":
    main()
