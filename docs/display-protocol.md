# Prizma display protocol v0.3

The desktop owns the framebuffer and registers the service `display`. Each client
looks up that name and creates one top-level window. The kernel supplies the
sender PID in every envelope. That PID identifies the window throughout its
lifetime. PID 0 delivers hardware input exclusively to the desktop.

The wire definitions are in [display_proto.h](../user/include/display_proto.h).
Each packet begins with a little-endian 32-bit type and carries exactly the
corresponding member of `DisplayPacket`. Header-only packets are four bytes.
`display_size` calculates the wire length and `display_decode` checks it. The
wire representation uses native x86-64 structure layout with 32-bit coordinates.
Strings are UTF-8 and must contain a NUL inside their fixed-size field. A client
accepts display events only from the service PID it originally contacted.

## Messages

| Direction | Type | Payload and effect |
| --- | --- | --- |
| Client → desktop | `D_CREATE` | Positive SHM ID, desired client width and height, app icon, title. |
| Desktop → client | `D_READY`, `D_RESIZE` | Geometry epoch, actual client width and height, maximized flag, US-layout flag. Repaint at the supplied size. |
| Desktop → client | `D_REJECT` | Creation failed. The client may exit or try again with a new request. |
| Client → desktop | `D_DAMAGE` | Epoch, ticket, SHM ID and a client-relative rectangle. The tile is ready in the transfer page. |
| Desktop → client | `D_ACK` | Ticket of a consumed or discarded tile. Its transfer page can be reused. |
| Client → desktop | `D_TITLE` | Replacement title, up to 95 bytes plus NUL. |
| Desktop → client | `D_FOCUS`, `D_BLUR` | Keyboard focus entered or left the window. |
| Desktop → client | `D_KEY` | ABI key event including make code, press/release, modifiers and UTF-8 text. |
| Desktop → client | `D_MOUSE` | Signed client-relative x/y, wheel delta, current button mask and changed-button mask. A captured drag can leave the client area. |
| Client → desktop | `D_ACTION` | Stable action ID and Turkish label. Re-declaring an ID updates its label. |
| Desktop → client | `D_INVOKE` | Declared action ID to execute. |
| Client → desktop | `D_LAYOUT_SET` | Requested layout, 0 for Turkish Q or 1 for US. |
| Desktop → client | `D_LAYOUT` | Broadcast after the desktop successfully calls `set_layout`. |
| Client → desktop | `D_OPEN_FILE` | Absolute VFS path. The desktop launches a separate viewer with the path as one argument. |
| Desktop → client | `D_CLOSE` | Request to close resources and exit. |
| Client → desktop | `D_DESTROY` | Release the image, mapping, decorations and taskbar entry. |

## Surfaces and damage

A libgui client allocates a shared object containing a 4,096-byte transfer page
followed by its draw buffer. Pixels are 32-bit `0x00RRGGBB` values. The client
draw buffer has a stride of one client width. Framebuffer pitch is independent.

1. The client maps the object and sends its ID in `D_CREATE`. The desktop checks
   the icon, title, dimensions, window limit and mapping result. It allocates a
   retained image and returns the actual dimensions and first epoch in `D_READY`.
2. `window_present` clips the requested damage to the canvas and marks intersecting
   32 × 32 tiles. It compares marked tiles with the previously submitted pixels.
   It packs a changed tile tightly at byte zero of the object and sends `D_DAMAGE`.
   Rectangles use an inclusive origin and an exclusive right and bottom edge.
3. The desktop checks the epoch and all four rectangle fields before doing address
   arithmetic. Each dimension must be in 1–32 and the whole rectangle must fit.
   It copies the tile to its retained image, composites the affected screen region
   if visible, and acknowledges the ticket. A late tile from an old epoch also
   gets an acknowledgement. The client keeps at most one tile in flight. It can
   continue drawing and receiving input while waiting.
4. On resize the client can reuse its allocation or create a larger one. The SHM ID
   in each damage packet identifies the source. The desktop maps a replacement
   before releasing the previous mapping. It rejects duplicate attachments across
   live windows and invalid IDs. The client redraws the new epoch in full.

The ABI exposes a page-aligned SHM mapping without its length. A desktop reading
a claimed full-window buffer could cross the end of the object. The transfer
protocol bounds every compositor read to the first x86 page, including when a
client supplies an undersized object. This costs a copy and an acknowledgement
per changed tile. The retained image also lets the desktop uncover or move a
window while the client is asleep. The graphics limits are 4,096 × 2,160 pixels,
16 windows and 16 actions per window.

The desktop keeps its own back buffer. A cursor move recomposites its old and new
footprints and any control whose hover state changed. Its receive timeout follows
the RTC minute boundary, pending closes and queued replies. It reaps exited
children and removes dead clients using the process list. A client that ignores
a close request for two seconds can be killed.

## Actions and input

IDs occupy up to 31 bytes and labels up to 63 bytes. For example, Files declares
`up` with the label **Yukarı git**. An invocation runs the same navigation code as
Backspace. Other initial actions are `clear`, `top`, `refresh` and `toggle_layout`.
Alt+1 through Alt+9 invoke actions in declaration order on the focused window.
The client dispatches them through `invoked`. The service owns the declarations
and can use the same invocation packet for a future agent interface.

The Windows key opens the launcher. Typing filters application names, arrows
change selection, Enter launches and Escape dismisses. Alt+F4 requests close.
The desktop initializes Turkish Q at startup and distributes layout changes
from both the taskbar and Settings. The ABI supplies no power-control syscall,
so the launcher contains application entries only.

## Building and checking the desktop

`make` builds static libgfx, libgui and the six graphical ELFs. The font builder
uses Pillow/FreeType with Noto Sans Regular, Medium and Bold and DejaVu Sans Mono.
The atlas contains printable ASCII, Latin-1 and the additional Turkish letters.
Faces are 13 px regular, 16 px regular, 15 px semibold, 15 px bold, 20 px bold and
15 px monospace. The title masks interpolate the supplied Medium and Bold weights.
Each glyph stores an offset, bearings, dimensions, advance and cropped 8-bit
coverage. All apps load the same `/fonts/ui.pzf` asset. Both font licenses ship
alongside it.

Override `NOTO_DIR` and `MONO_FONT` for another font installation. Builds with
the source fonts and Pillow regenerate the atlas. Other machines use the bundled
snapshot. To regenerate that snapshot on the standard font installation, run
`python3 tools/mkfont.py user/root/fonts/ui.pzf`.

On Linux, `make screens` builds the production app and desktop sources against
the host syscall implementation. It runs them as separate processes, uses real
pipes for the shell and a padded in-memory framebuffer, and saves PNGs under
`build/screens/`. The harness uses the staged initrd as its read-only filesystem.
Its RTC and memory totals are fixtures. `make test` runs the kernel and userspace
self-tests separately in QEMU.
