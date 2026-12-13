"""Exercise the real ELF entry points with the host ABI and save their composited pixels."""
import mmap
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import tempfile
import time

from PIL import Image, ImageChops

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
            self.send(struct.pack("<4I8siiIiIii", 1, mod, code, pressed,
                                  text.encode() if pressed else b"", 0, 0, 0, 0, 0, 0, 0))

    def type(self, text):
        for c in text:
            self.key(0, c)

    def move(self, x, y, buttons=0, wheel=0):
        self.send(struct.pack("<4I8siiIiIii", 2, 0, 0, 0, b"", x - self.x, y - self.y, buttons, wheel, 0, 0, 0))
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


KEY = dict(f12=0x58, l=0x26, t=0x14, w=0x11, f=0x21, r=0x13, d=0x20, enter=0x1c, tab=0x0f, esc=1, pgdn=0x151, end=0x14f, home=0x147)


D_CREATE, D_DAMAGE, D_DESTROY, D_READY, D_ACK = 0x50330001, 0x50330003, 0x50330004, 0x50330008, 0x5033000A
D_SUSPEND, D_RELEASE, D_RESUME, D_BUFFER = 0x5033001A, 0x5033001B, 0x5033001C, 0x5033001D
IDLE = 2.0  # IDLE_MS in user/desktop/desktop.h


def mapped(pid):
    """Names of the shared pixel buffers a process has mapped."""
    names = set()
    for line in Path(f"/proc/{pid}/maps").read_text().splitlines():
        parts = line.split()
        if len(parts) > 5 and "/shm." in parts[5]:
            names.add(parts[5].rsplit("/", 1)[1])
    return names


def same(a, b, what="the screen"):
    box = ImageChops.difference(a, b).getbbox()
    assert box is None, f"{what} changed: pixels differ in {box}"


def asleep(s):
    """Waits until the desktop holds no window buffers: every window was compressed and released."""
    s.until(lambda: not mapped(s.proc.pid), IDLE + 4)
    clients = [int(p.name[4:]) for p in s.directory.glob("pid.*") if int(p.name[4:]) != s.proc.pid]
    for pid in clients:
        if (s.directory / f"pid.{pid}").exists() and Path(f"/proc/{pid}").exists():
            assert not mapped(pid), "a client still maps its buffer after the desktop released it"


def hostile(s):
    """A client that talks to the desktop by hand, with the right protocol and wrong numbers. The desktop
    reads the window pixels straight out of the client's shared memory, so it must check every rectangle
    against the buffer it made, and stay up and keep acknowledging whatever it is sent."""
    pid = os.getpid()
    fifo = s.directory / f"pid.{pid}"
    os.mkfifo(fifo)
    box = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
    spool = s.directory / f"out.{s.proc.pid}"

    def receive(kind):
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            try:
                sender, length, offset = struct.unpack("<IIq", os.read(box, 16))
            except BlockingIOError:
                time.sleep(.01)
                continue
            with spool.open("rb") as file:
                file.seek(offset)
                data = file.read(length)
            if struct.unpack_from("<I", data)[0] == kind:
                return data
        raise RuntimeError(f"no message {kind:#x} from the desktop")

    s.send(struct.pack("<Iiii96s", D_CREATE, 300, 200, 0, b"hostile"), pid)
    epoch, width, height, _, _, shm = struct.unpack_from("<Iiiiii", receive(D_READY), 4)
    assert (width, height) == (300, 200)
    with (s.directory / f"shm.{shm}").open("r+b") as file:
        pixels = mmap.mmap(file.fileno(), 0)
    assert len(pixels) == width * height * 4  # the desktop made exactly the buffer it describes
    pixels[:] = struct.pack("<I", 0xff0000) * (width * height)

    def damage(epoch, ticket, x, y, w, h):
        s.send(struct.pack("<IIIiiii", D_DAMAGE, epoch, ticket, x, y, w, h), pid)
        assert struct.unpack_from("<I", receive(D_ACK), 4)[0] == ticket  # always acknowledged

    damage(epoch, 1, 0, 0, width, height)
    s.settle()
    assert (255, 0, 0) in {color for _, color in s.image().getcolors(maxcolors=1 << 22)}
    for ticket, rect in enumerate(((0, 0, width + 1, height), (0, 0, width, height + 1), (1, 0, width, height),
                                   (-1, 0, 10, 10), (0, -5, 10, 10), (0, 0, 0, 10), (0, 0, 10, 0),
                                   (0, 0, -10, 10), (2 ** 31 - 1, 0, 2 ** 31 - 1, 5), (0, 0, 2 ** 31 - 1, 2 ** 31 - 1),
                                   (-2 ** 31, -2 ** 31, 2 ** 31 - 1, 2 ** 31 - 1), (100, 100, 2 ** 31 - 1, 1)), 2):
        damage(epoch, ticket, *rect)
        damage(epoch + 7, ticket + 100, 0, 0, width, height)  # a stale or invented epoch
    s.settle()
    sleep_protocol(s, pid, receive, damage, epoch, shm, pixels, width, height)
    s.send(struct.pack("<I", D_DESTROY), pid)
    s.settle()
    pixels.close()
    os.close(box)


def sleep_protocol(s, pid, receive, damage, epoch, shm, pixels, width, height):
    """The idle protocol seen from a client that lies: answers out of turn, with wrong epochs, writes
    after it released and asks for the buffer twice. The desktop must stay up and the image must survive."""
    def send(kind, value):
        s.send(struct.pack("<II", kind, value), pid)

    def sleeping():
        s.until(lambda: f"shm.{shm}" not in mapped(s.proc.pid), 3)

    # Noise needs raw tiles, stripes need palettes and runs, flat red needs a single colour.
    rng = bytes((i * 2654435761 >> 7) & 255 for i in range(width * 40 * 4))
    expect = bytearray(width * height * 4)
    for y in range(height):
        for x in range(0, width, 1):
            i = (y * width + x) * 4
            if y < 40 and x < width // 2:
                expect[i:i + 4] = rng[(y * width + x) * 4 % len(rng):][:3] + b"\0"
            elif y >= 100 and (x // 7) % 3 == 0:
                expect[i:i + 4] = struct.pack("<I", 0x336699 + y)
            else:
                expect[i:i + 4] = struct.pack("<I", 0xff0000)
    pixels[:] = bytes(expect)
    damage(epoch, 50, 0, 0, width, height)
    send(D_RELEASE, epoch)  # nothing was asked: ignored
    send(D_RESUME, epoch)   # it still has the buffer: ignored
    assert struct.unpack_from("<I", receive(D_SUSPEND), 4)[0] == epoch
    send(D_RELEASE, epoch + 5)  # the wrong epoch does not release anything
    s.settle()
    assert f"shm.{shm}" in mapped(s.proc.pid)
    damage(epoch, 51, 0, 0, 10, 10)  # damage means it kept the buffer: the desktop stops waiting for an answer
    assert struct.unpack_from("<I", receive(D_SUSPEND), 4)[0] == epoch  # and asks again once it is quiet
    send(D_RELEASE, epoch)
    sleeping()
    s.settle()
    before = s.image()
    pixels[:] = bytes(width * height * 4)  # writes after the release must not show: it is not read any more
    damage(epoch, 52, 0, 0, width, height)
    s.settle()
    same(before, s.image(), "a window that wrote after it released its buffer")
    send(D_RESUME, epoch + 1)  # wrong epoch: no buffer
    send(D_RESUME, epoch)
    ready = receive(D_BUFFER)
    e2, w2, h2, _, _, shm2 = struct.unpack_from("<Iiiiii", ready, 4)
    assert (e2, w2, h2) == (epoch, width, height) and shm2 != shm
    with (s.directory / f"shm.{shm2}").open("r+b") as file:
        fresh = mmap.mmap(file.fileno(), 0)
    assert bytes(fresh[:]) == bytes(expect), "the buffer after a resume differs from the image before the suspend"
    send(D_RESUME, epoch)  # already awake: ignored
    damage(epoch, 53, 0, 0, 10, 10)
    assert struct.unpack_from("<I", receive(D_SUSPEND), 4)[0] == epoch
    send(D_RELEASE, epoch)
    s.until(lambda: f"shm.{shm2}" not in mapped(s.proc.pid), 3)
    fresh.close()
    s.settle()
    assert (255, 0, 0) in {color for _, color in s.image().getcolors(maxcolors=1 << 22)}  # drawn from the compressed image


def sleep_apps(s):
    """Idle windows are compressed and released. Input, partial redraws, minimizing and resizing bring
    them back, and what is on the screen never changes because of it."""
    down, up = 0x150, 0x148

    def shot():
        s.settle()
        return s.image()

    s.launch("dos")
    s.click(186, 221)  # the Sistem folder has entries to select
    s.move(700, 700)  # the pointer stays out of the window
    s.key(down)
    first = shot()
    s.key(down)
    second = shot()
    assert ImageChops.difference(first, second).getbbox()
    s.key(up)
    same(first, shot())
    asleep(s)
    same(first, shot(), "the compressed window")
    s.key(down)  # the key wakes the window: it gets its buffer before the event, then redraws one row
    same(second, shot(), "a partial redraw after a resume")
    asleep(s)
    s.key(up)
    same(first, shot())

    # Minimizing compresses at once, long before the idle delay.
    begin = time.monotonic()
    s.click(861, 62)
    asleep(s)
    assert time.monotonic() - begin < IDLE
    s.click(170, 766)  # its taskbar button: the window comes back as it was
    s.move(700, 700)
    same(first, shot())

    # Maximizing a sleeping window gives the client its old buffer first, then the new one.
    asleep(s)
    s.click(400, 57)
    s.click(400, 57)
    maximized = shot()
    assert maximized.getpixel((3, 123)) != DESK
    asleep(s)
    same(maximized, shot())
    s.click(400, 20)
    s.click(400, 20)
    s.move(700, 700)
    same(first, shot())
    s.key(0x3e, mod=4)
    s.settle()


def ufuk(s):
    """The browser on the local test pages: a screenshot of every page and the main interactions."""
    base = "Sistem:/Ayarlar/ufuk-test/"
    s.launch("ufuk")
    # The window opens at the first cascade position; a double click on its title bar maximizes it.
    s.click(400, 57)
    s.click(400, 57)
    s.settle()
    s.save("ufuk-start")

    def go(url):
        s.key(KEY["l"], mod=2)
        s.type(url)
        s.key(KEY["enter"])
        s.settle()

    for page in ("yazi", "listeler", "tablolar", "baglantilar", "css", "turkce", "gorsel", "yerlesim"):
        go(base + page + ".html")
        s.save("ufuk-" + page)
    go(base + "uzun.html")
    s.key(KEY["pgdn"])
    s.key(KEY["pgdn"])
    s.save("ufuk-uzun")

    # Find in page: matches are highlighted and counted.
    s.key(KEY["f"], mod=2)
    s.type("kaydırma")
    s.save("ufuk-bul")
    s.key(KEY["esc"])

    # Forms: type into a field, pick a select option, toggle a checkbox and submit (GET).
    go(base + "form.html")
    s.click(480, 275)  # name field: the caret goes to the end of "Ayşe"
    s.type(" Yılmaz")
    s.key(0x0e)
    s.click(335, 519)  # checkbox: off
    s.click(436, 542)  # radio B
    s.save("ufuk-form-doldur")
    s.click(364, 443)  # select: opens the options menu drawn by the desktop
    s.save("ufuk-secim-menusu")
    s.click(410, 466)  # first option
    s.click(100, 400)
    s.key(KEY["end"])
    s.save("ufuk-form-alt")
    s.click(432, 669)  # "Ara": GET to form.html?... with the typed values
    s.settle()
    s.save("ufuk-form-gonderildi")

    # Links: hover shows the address in the status line, a click navigates, Alt+Left returns.
    go(base + "baglantilar.html")
    s.move(380, 284)
    s.save("ufuk-baglanti-ustunde")
    s.click(380, 284)
    s.settle()
    s.key(0x14b, mod=4)  # Alt+Left
    s.settle()
    s.move(380, 284, 2)  # right button: the page context menu with link entries
    s.move(380, 284)
    s.save("ufuk-sag-tik-menusu")
    s.key(KEY["esc"])
    s.move(1000, 300)

    js_pages(s, go, base)

    # Tabs and bookmarks.
    s.key(KEY["t"], mod=2)
    go(base + "listeler.html")
    s.key(KEY["d"], mod=2)
    s.save("ufuk-sekmeler-yer-imi")
    assert (s.directory / "ev" / ".ufuk" / "yer-imleri").read_text().startswith(base + "listeler.html\tListeler")
    s.key(KEY["w"], mod=2)
    s.settle()
    s.key(0x3e, mod=4)  # Alt+F4 closes the browser
    s.settle()


def js_pages(s, go, base):
    """Pages whose content comes from scripts: counter, to-do list, timers, fetch, storage, validation,
    styles, an endless loop that must be stopped, errors in the developer console and dialogs."""
    go(base + "js-sayac.html")
    s.save("ufuk-js-sayac")
    for _ in range(3):
        s.click(353, 364)  # Artır
    for _ in range(5):
        s.click(443, 364)  # Azalt: the count ends at -2 and turns red
    s.save("ufuk-js-sayac-tiklandi")
    s.click(538, 364)  # Sıfırla, an onclick attribute
    s.settle()

    go(base + "js-yapilacaklar.html")
    s.click(493, 256)
    s.type("Çay demle")
    s.key(KEY["enter"])  # the submit handler calls preventDefault and adds the item
    s.click(352, 321)  # a click on the first item crosses it out
    s.save("ufuk-js-yapilacaklar")

    go(base + "js-form.html")
    s.click(400, 506)  # empty form: validation errors, the submit is cancelled
    s.save("ufuk-js-form")

    for page in ("js-fetch", "js-stil"):
        go(base + page + ".html")
        s.save("ufuk-" + page)
    go(base + "js-zamanlayici.html")
    time.sleep(1.6)
    s.save("ufuk-js-zamanlayici")
    go(base + "js-depolama.html")
    s.save("ufuk-js-depolama")
    s.key(KEY["r"], mod=2)
    s.settle()
    s.save("ufuk-js-depolama-yenilendi")  # the counter went up: localStorage persisted

    go(base + "js-sonsuz.html")
    time.sleep(4.5)
    s.save("ufuk-js-sonsuz")
    s.key(KEY["end"])  # the browser still answers after the loop was cut off
    s.settle()

    go(base + "js-hata.html")
    s.key(KEY["f12"])
    s.type("document.title + ' / ' + [1, 2, 3].map(x => x * 2)")
    s.key(KEY["enter"])
    s.save("ufuk-js-konsol")
    s.key(KEY["f12"])

    go(base + "js-dialog.html")
    s.click(362, 263)  # alert
    s.save("ufuk-js-dialog-alert")
    s.key(KEY["enter"])
    s.click(465, 263)  # confirm, cancelled with Esc
    s.key(KEY["esc"])
    s.click(580, 263)  # prompt
    s.type("Ali")
    s.save("ufuk-js-dialog-prompt")
    s.key(KEY["enter"])
    s.save("ufuk-js-dialog")


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    s = Session()
    try:
        s.launch("dos")
        # Place the two windows at the positions in the Klasik reference.
        s.drag((290, 62), (410, 60))
        s.click(548, 40 + 40 + 86 + 18)
        s.save("files")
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
        s.save("editor")
        # Drag the bottom right corner: the window is drawn again at the new size.
        s.drag((895, 501), (1100, 650))
        s.save("editor-resized")
        s.click(400, 57)
        s.click(400, 57)
        s.save("editor-maximized")
        s.click(400, 20)
        s.click(400, 20)
        s.save("editor-restored")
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

        s.key(0x3e, mod=4)  # close Ayarlar
        s.settle()
        sleep_apps(s)
        hostile(s)
        ufuk(s)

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
