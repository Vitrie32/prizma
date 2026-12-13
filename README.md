# Prizma

<img src="docs/brand/logo.svg" width="72" alt="Prizma logo">

A hobby operating system written from scratch for x86_64, in C. Boots with
[Limine](https://github.com/limine-bootloader/limine) on BIOS and UEFI.

## What makes Prizma different

- **Agent-native.** Every app will describe its actions and current state in a machine-readable
  form, so an AI agent or a script can drive any app directly instead of reading pixels.
  IPC (v0.3) and the window server (v0.4) are designed around this.
- **Instant and small.** Boot in under a second, the whole system under 10 MB. Today the kernel
  is ~250 KB and the initrd with every program ~190 KB.
- **Turkish first.** Turkish Q keyboard by default, UTF-8 everywhere.

## Status

**v0.5.0 "Zümrüt"**: Prizma's own layout, right-click everywhere.

- Volumes instead of a Unix tree: `Ev:` (your persistent disk), `Sistem:` (read-only, with
  `Programlar`, `Ayarlar`, `Yazı Tipleri`), `Geçici:` (memory). Paths look like
  `Ev:/Belgeler/notlar.txt`; a path starting with `/` stays on the current volume
- Right-click menus, drawn by the desktop so every app looks the same: desktop, title bars,
  taskbar buttons, Dosyalar, Metin düzenleyici, Terminal
- Clipboard: Ctrl+C / Ctrl+X / Ctrl+V and selection (Shift+arrows, mouse drag, Ctrl+A) in the
  editor; paste in Terminal (Ctrl+Shift+V or right-click)
- Window snapping (drag to a screen edge, or Win + arrow keys), Alt+Tab switcher, resizing from
  the right and bottom edges; the start menu opens when the Windows key is released on its own

**v0.4.0 "Safir"**: files that stay.

- A persistent FAT32 disk (`disk.img`, 64 MiB, created on the first `make run` and kept by `make clean`);
  it also opens on Linux: `mdir -i disk.img ::/`
- Kernel: PCI, virtio-blk, sector cache, VFS with mounts, FAT32 with long (Turkish) file names,
  working directory per process, relative paths
- Dosyalar: new folder, new text file, rename, delete (with confirmation); starts in `Ev:`
- Metin düzenleyici: edit and save text (Ctrl+S); system files open read-only
- Shell: `cd`, `pwd`, `> >> <` redirection; new `mkdir`, `rm [-r]`, `mv`, `cp`, `touch`
- Start menu: Yeniden başlat / Kapat. The keyboard layout is remembered across reboots
- New logo ("Kesik P") and mouse cursor; absolute mouse in QEMU, no pointer grab needed
- `make test` runs `fstest` and then checks the disk image with `fsck.fat` and mtools

**v0.3.0 "Ametist"**: the graphical desktop.

- Desktop shell in user space: full-width taskbar, start menu with search (Windows key), clock,
  TR/US keyboard switch; windows can be moved, focused, minimized, maximized and closed (Alt+F4)
- Apps: Terminal (runs `sh` over pipes), Dosyalar (files), Metin görüntüleyici, Sistem izleyici
  (processes, can end one), Ayarlar (keyboard layout, about)
- Antialiased Noto Sans and DejaVu Sans Mono text with Turkish letters, rendered into a font atlas at build time
- Display protocol over kernel messages and shared memory; every app also declares named actions
  (`docs/display-protocol.md`), the base for driving apps programmatically
- Kernel: PS/2 mouse, key events, display ownership, shared memory, mailboxes, pipes, kill,
  RTC clock, FPU/SSE state per thread
- `make screens` renders the desktop and every app on the host into PNGs for quick visual checks

**v0.2.0 "Kuvars"**: processes and user mode.

- Preemptive round-robin scheduler with kernel threads, sleep and wait queues
- Per-process address spaces; programs run in ring 3 and enter the kernel with `syscall`
- 16 system calls (`kernel/include/prizma/abi.h`): files, processes, memory, system info
- Static ELF64 loader; a crashing program is killed, the kernel keeps running
- Read-only VFS over an initrd (USTAR archive loaded by Limine)
- Userspace: a small libc and `init`, `sh`, `ls`, `cat`, `echo`, `ps`, `mem`, `uptime`, `hello`
- Console line editing in the kernel (echo, UTF-8 aware backspace, Ctrl+C, Ctrl+L)

**v0.1.0 "Kristal"**: the kernel core.

- Limine boot (BIOS and UEFI), higher-half kernel, serial and framebuffer console
- GDT/TSS with IST stacks, IDT with register dumps on CPU exceptions
- Bitmap physical memory manager, own page tables (W^X, NX), kernel heap
- PIC, PIT, PS/2 keyboard (Turkish Q and US layouts), kernel shell (`kshell` on the command line)
- Self-tests in the kernel and in user mode, run headless with `make test`

## Build and run

Needs `clang`, `ld.lld`, `llvm-ar`, GNU `make` and `tar`, `xorriso`, `git` and `qemu-system-x86_64`
(plus OVMF for UEFI). Limine is fetched on the first build.

```sh
make            # build/prizma.iso
make run        # boot in QEMU (BIOS); serial output goes to the terminal
make run-uefi   # boot in QEMU with OVMF
make test       # headless self-test, exits non-zero on failure
```

The shell reads from both the PS/2 keyboard (QEMU window) and the serial port (terminal).

## Layout

```
boot/               Limine configuration
kernel/linker.ld    Higher-half link layout
kernel/include/     Headers (limine.h is vendored from Limine)
kernel/src/arch     GDT, IDT, interrupt stubs, entry point
kernel/src/mm       Physical memory, paging, heap
kernel/src/drivers  Serial, framebuffer console, PIC, PIT, keyboard, power
kernel/src/lib      String functions, printf, logging and panic
kernel/src/fs       Read-only VFS and USTAR initrd reader
kernel/src/shell    Kernel shell and self-tests
user/include/       Userspace syscall and libc headers
user/lib/           Program entry, syscall wrappers, console I/O and allocator
user/bin/           Static user programs, installed in Sistem:/Programlar
user/root/          Files staged into the Sistem: volume (etc -> Ayarlar, fonts -> Yazı Tipleri)
user/user.ld        Userspace ELF layout at 0x400000
tools/psf2c.py      Converts a PSF console font into the C glyph table
```

## Roadmap

The end goal is a graphical desktop OS: windows, a taskbar, apps, mouse and keyboard.

- v0.5: Agent interface: an outside agent can list and invoke every app's actions; USB tablet input
- Later: storage drivers, networking, SMP, audio
- Later: storage (AHCI/NVMe) and file systems, USB input, networking, SMP

## License

MIT. The embedded font glyphs come from Terminus Font (SIL OFL 1.1), see `docs/FONT-LICENSE`.
