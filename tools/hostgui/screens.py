"""Exercise the real ELF entry points with the host ABI and save their composited pixels."""
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import tempfile
import time

from PIL import Image

W, H, PITCH = 1280, 800, 1280 * 4 + 64
BIN, ROOT, OUT = (Path(p).resolve() for p in sys.argv[1:])
INK = (26, 26, 26)
DESK = (201, 214, 227)


class Session:
    def __init__(self):
        self.temp = tempfile.TemporaryDirectory(prefix="prizma-gui-")
        self.directory = Path(self.temp.name)
        self.proc = subprocess.Popen([BIN / "desktop"], cwd=self.directory, start_new_session=True,
                                     env=dict(os.environ, PZ_HOST_BIN=str(BIN), PZ_HOST_ROOT=str(ROOT),
                                              PZ_START=str(int(time.monotonic() * 1000) - 134000)))
        self.spool = (self.directory / "out.0").open("wb", buffering=0)
        self.until(lambda: (self.directory / "layout").exists())
        self.target = self.directory / f"pid.{self.proc.pid}"
        self.x, self.y = W // 2, H // 2

    def until(self, predicate, timeout=8):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                raise RuntimeError(f"desktop exited with {self.proc.returncode}")
            if predicate():
                return
            time.sleep(.01)
        raise RuntimeError("host GUI failed to reach the expected state")

    def send(self, data, sender=0):
        if sender:
            with (self.directory / f"out.{sender}").open("ab") as file:
                offset = file.tell()
                file.write(data)
        else:
            offset = self.spool.tell()
            self.spool.write(data)
        with self.target.open("wb", buffering=0) as fifo:
            fifo.write(struct.pack("<IIq", sender, len(data), offset))

    def key(self, code, text="", mod=0):
        for pressed in (1, 0):
            self.send(struct.pack("<4I8siiIi", 1, mod, code, pressed,
                                  text.encode() if pressed else b"", 0, 0, 0, 0))

    def type(self, text):
        for c in text:
            self.key(0, c)

    def move(self, x, y, buttons=0, wheel=0):
        self.send(struct.pack("<4I8siiIi", 2, 0, 0, 0, b"", x - self.x, y - self.y, buttons, wheel))
        self.x, self.y = x, y

    def click(self, x, y):
        self.move(x, y, 1)
        self.move(x, y)

    def drag(self, start, end):
        self.move(*start, 1)
        self.move(*end, 1)
        self.move(*end)

    def launch(self, query):
        self.key(0x15b)
        self.type(query)
        self.key(0x1c)
        self.settle()

    def image(self):
        raw = (self.directory / "screen").read_bytes()
        return Image.frombytes("RGB", (W, H), raw, "raw", "BGRX", PITCH, 1)

    def settle(self):
        # Wait for client rendering, tile ACKs and cursor/decor damage to drain.
        time.sleep(.12)
        spool = self.directory / f"out.{self.proc.pid}"
        end = time.monotonic() + 8
        while time.monotonic() < end:
            n = spool.stat().st_size
            time.sleep(.14)
            if self.proc.poll() is not None:
                raise RuntimeError("desktop stopped")
            if n == spool.stat().st_size:
                return
        raise RuntimeError("display did not settle")

    def save(self, name):
        self.settle()
        self.image().save(OUT / (name + ".png"))

    def close(self):
        self.spool.close()
        os.killpg(self.proc.pid, signal.SIGTERM)
        self.proc.wait()
        self.temp.cleanup()


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    s = Session()
    try:
        s.launch("dos")
        # Place the two windows at the positions in the Klasik reference.
        s.drag((290, 62), (410, 60))
        s.click(548, 40 + 40 + 86 + 18)
        s.save("files")
        assert s.image().getpixel((340, 125)) != DESK
        s.launch("term")
        s.drag((380, 115), (692, 269))
        s.type("mem")
        s.key(0x1c)
        s.settle()
        s.type("cat /etc/motd")
        s.key(0x1c)
        s.settle()
        s.move(1012, 611)
        s.save("terminal")
        s.key(0x15b)
        s.move(238, 545)
        s.save("desktop")
        assert s.image().getpixel((20, 480)) == (255, 255, 255)
        s.key(0x15b)

        # Exercise minimize/restore, maximize/restore and graceful Alt+F4.
        s.click(1104, 270)
        s.settle()
        assert s.image().getpixel((1125, 440)) == DESK
        s.click(290, 775)
        s.settle()
        assert s.image().getpixel((1125, 440)) != DESK
        s.click(1142, 270)
        s.settle()
        assert s.image().getpixel((3, 123)) != DESK
        s.click(1212, 20)
        s.key(0x3e, mod=4)
        s.settle()
        s.key(0x3e, mod=4)
        s.settle()

        s.launch("metin")
        s.save("viewer")
        s.key(0x3e, mod=4)
        s.settle()
        s.launch("sistem")
        s.save("monitor")
        s.key(0x3e, mod=4)
        s.settle()
        s.launch("ayar")
        s.save("settings")
        s.key(2, mod=4)  # Invoke the settings app's first declared action.
        s.until(lambda: (s.directory / "layout").read_text() == "us")
        s.click(1155, 773)
        s.until(lambda: (s.directory / "layout").read_text() == "tr")

        # Short, unknown and unauthorized messages must leave the desktop intact.
        for data in (b"", b"x", struct.pack("<I", 0xffffffff), struct.pack("<I", 0x50330004)):
            s.send(data, 987654)
        s.key(0x15b)
        s.settle()
        assert s.image().getpixel((20, 480)) == (255, 255, 255)
    finally:
        s.close()
    print(f"Host GUI passed. Screenshots in {OUT}")


if __name__ == "__main__":
    main()
