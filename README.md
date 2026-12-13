# Prizma

A hobby operating system written from scratch for x86_64, in C. Boots with
[Limine](https://github.com/limine-bootloader/limine) on BIOS and UEFI.

**v0.1.0 "Kristal"** is the first kernel release:

- Limine boot protocol, higher-half kernel at `0xffffffff80000000`
- Serial (COM1) and framebuffer text console with a Terminus font and ANSI colors
- GDT with TSS and separate IST stacks for double faults and NMIs
- IDT with all 256 vectors; CPU exceptions print a full register dump
- Physical memory manager (bitmap), 4-level paging with the kernel's own page tables (W^X, NX)
- Kernel heap (`kmalloc` / `kfree` / `krealloc`), grows on demand
- 8259 PIC, PIT timer at 100 Hz, PS/2 keyboard
- A small kernel shell: `help`, `mem`, `cpu`, `memmap`, `uptime`, `peek`, `sleep`, `reboot`, ...
- Built-in self-tests that run headless in QEMU (`make test`)

## Build and run

Needs `clang`, `ld.lld`, `make`, `xorriso`, `git` and `qemu-system-x86_64`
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
kernel/src/shell    Kernel shell and self-tests
tools/psf2c.py      Converts a PSF console font into the C glyph table
```

## Roadmap

The end goal is a graphical desktop OS: windows, a taskbar, apps, mouse and keyboard.

- v0.2: Graphics layer (double-buffered framebuffer, shapes, scalable text), PS/2 mouse, LAPIC timer, kernel threads and a scheduler
- v0.3: User mode, system calls, processes; VFS with an initrd and an ELF loader
- v0.4: Window server and compositor in user space, first desktop shell (taskbar, windows, cursor)
- v0.5: Apps: terminal, file manager, settings; a small C library for them
- Later: storage (AHCI/NVMe) and file systems, USB input, networking, SMP

## License

MIT. The embedded font glyphs come from Terminus Font (SIL OFL 1.1), see `docs/FONT-LICENSE`.
