# Prizma display protocol v0.6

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
| Client → desktop | `D_CREATE` | Desired client width and height, app icon, title. |
| Desktop → client | `D_READY`, `D_RESIZE` | Geometry epoch, actual client width and height, maximized flag, US-layout flag and the ID of the shared pixel buffer for this epoch. Map it, repaint at the supplied size. |
| Desktop → client | `D_REJECT` | Creation failed. The client may exit or try again with a new request. |
| Client → desktop | `D_DAMAGE` | Epoch, ticket and one client-relative rectangle that changed in the buffer of that epoch. |
| Desktop → client | `D_ACK` | Ticket of a consumed or discarded damage packet. The client may send the next one. |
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
| Desktop → client | `D_SUSPEND` | Epoch whose buffer the desktop wants to release (the window has been idle). |
| Client → desktop | `D_RELEASE` | Epoch of the `D_SUSPEND` that was accepted: the buffer is unmapped and will not be touched. |
| Client → desktop | `D_RESUME` | Epoch of a released buffer that is needed again before drawing. |
| Desktop → client | `D_BUFFER` | The buffer of the current epoch again, same payload as `D_RESIZE`; it already holds the window's image. |

## Surfaces and damage

Each window's pixels exist once, in a shared memory object that the desktop creates and the
client maps. Pixels are 32-bit `0x00RRGGBB` values and the buffer is exactly the client width
times the client height, with a stride of one client width. Framebuffer pitch is independent.
The desktop makes the object, rather than trusting a size announced by the client, because the
ABI exposes a page-aligned SHM mapping without its length: only the creator knows how far a
read may go.

1. The client sends `D_CREATE`. The desktop checks the icon, title, dimensions and window limit,
   makes a buffer for the first frame and returns its ID, the actual dimensions and the first
   epoch in `D_READY`. The client maps the object, fills it white and draws.
2. `window_present` clips the requested damage to the canvas and unions it into one pending
   rectangle. When nothing is in flight the client sends it as `D_DAMAGE` (rectangles use an
   inclusive origin and an exclusive right and bottom edge). While a packet is unacknowledged
   the client keeps drawing and accumulating; the union goes out as one packet after the
   `D_ACK`. There is no per-tile comparison and no second copy of the pixels in the client.
3. The desktop checks the epoch and the rectangle against the dimensions of the buffer it
   created, composites the affected screen region straight from the shared memory if visible,
   and acknowledges the ticket. A packet with an old epoch or an invalid rectangle is
   ignored and still acknowledged, so a client cannot make the desktop read outside the
   object. The client may be drawing while the desktop reads; a torn frame is possible, a
   crash is not.
4. A resize (edge drag, maximize, snap) gives the window a new epoch and a new buffer, announced
   by `D_RESIZE`. The client maps it, unmaps the old one and redraws everything. Until the
   first `D_DAMAGE` of the new epoch arrives, the desktop keeps showing the previous buffer
   where it overlaps the new window and leaves the rest white; that packet makes the new
   buffer current and the desktop unmaps the previous one. A buffer replaced before the client
   used it is released at once, and a client whose `shm_map` of such an ID fails with
   `ENOENT` waits for the newer `D_RESIZE` that is already queued behind it.

Hidden or covered windows cost nothing but their buffer: the desktop recomposites from the
live buffer whenever it must uncover or move a window, even while the client sleeps. The graphics
limits are 4,096 × 2,160 pixels, 16 windows and 16 actions per window. The kernel allows 32 SHM
mappings per process, which is what the desktop's two buffers per window (current and next)
can use at most.

The desktop has no back buffer. Damage is collected (nearby rectangles merge) and composited
once the message queue is empty. Each damaged rectangle is cut into tiles of at most
256 × 32 pixels (8,192 pixels, 32 KB); every layer of a tile (background, windows in z-order,
taskbar, menus, overlays, cursor) is drawn into one scratch buffer and the finished tile is
copied to the framebuffer, so the screen never shows a half-drawn frame. A cursor move
recomposites its old and new footprints and any control whose hover state changed. Its receive timeout follows
the RTC minute boundary, pending closes and queued replies. It reaps exited
children and removes dead clients using the process list. A client that ignores
a close request for two seconds can be killed.

## Sleeping windows

A window whose pixels have not changed and that has received no event for `IDLE_MS` (2 s, in
`user/desktop/desktop.h`) is compressed by the desktop and its buffer is freed; a minimized
window goes after `MINIMIZED_MS`. The image is kept in the desktop's heap as 32 × 32 pixel
tiles, each a palette of up to 128 colors plus run lengths (raw 24-bit pixels for a tile with
more colors), with an offset table so that compositing a damage rectangle decodes only the tiles
it touches. Colors keep their low 24 bits. `user/desktop/pack.c` has the format.

1. The desktop sends `D_SUSPEND` with the epoch (only when it has no `next` buffer and nothing
   is queued for the client) and from then on holds back everything else it would send, so
   nothing can reach the client between `D_SUSPEND` and the answer.
2. A client accepts when no damage is unacknowledged or unsent: it unmaps the buffer and
   answers `D_RELEASE`. Otherwise it ignores the request, and its `D_DAMAGE` tells the desktop
   that it kept the buffer (any damage cancels the request).
3. On `D_RELEASE` with the right epoch the desktop codes the buffer, unmaps it and frees it
   (the kernel frees the pages once both sides have unmapped). If memory is short, an event is
   waiting or a resize is under way, it sends `D_BUFFER` with the same object instead.
4. While a window sleeps the desktop composites it from the compressed tiles. A late or
   wrong `D_RELEASE`, `D_RESUME` with another epoch or in another state, and `D_DAMAGE` from a
   sleeping window are ignored (the damage is still acknowledged).
5. The desktop wakes a window before it sends it any event, and before it resizes it: it makes a
   new object, decodes the image into it and sends `D_BUFFER`, which always precedes the event
   or `D_RESIZE`. A client that needs the buffer first (`window_buffer`) sends `D_RESUME` and
   waits for `D_BUFFER`. If the desktop cannot make a buffer the client is disconnected.

`gui.c` does this on its own. The pixels are reachable through `window_buffer()` only: while the
buffer is released `Window.surface` keeps its size but `pixels` is NULL, and a `window_present` with
nothing drawn since is dropped. Apps need no other change.

Every buffer costs the desktop and the client a mapping: the kernel does not reuse the address range
of an unmapped object, so each sleep and wake cycle advances it.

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
coverage. All apps map the same `/fonts/ui.pzf` asset with `map_file`, which shares its pages between processes (a process falls back to reading it into private memory if the call fails). Both font licenses ship
alongside it.

Override `NOTO_DIR` and `MONO_FONT` for another font installation. The browser atlas `web.pzf` is stored uncompressed (`PZW2`) so Ufuk can map it the same way. Builds with
the source fonts and Pillow regenerate the atlas. Other machines use the bundled
snapshot. To regenerate that snapshot on the standard font installation, run
`python3 tools/mkfont.py user/root/fonts/ui.pzf`.

On Linux, `make screens` builds the production app and desktop sources against
the host syscall implementation. It runs them as separate processes, uses real
pipes for the shell and a padded in-memory framebuffer, implements `map_file` and `poll` with the host's `mmap` and `poll`, includes a client that sends the desktop damage rectangles with wrong numbers, and saves PNGs under
`build/screens/`. The harness uses the staged initrd as its read-only filesystem.
Its RTC and memory totals are fixtures. `make test` runs the kernel and userspace
self-tests separately in QEMU.
