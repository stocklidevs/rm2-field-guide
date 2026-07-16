# hello-eink

The smallest complete rM2 AppLoad app: one C file, no dependencies beyond
libc, no build system beyond a single `zig cc` invocation. It exists to show
every core idiom this guide covers in one place, small enough to read start
to finish in a few minutes.

## What it demonstrates

- **The qtfb protocol** (chapter 3) -- connecting to `/tmp/qtfb.sock`,
  sending a custom-init message with the `QTFB_KEY` AppLoad hands you, and
  mapping the shared-memory framebuffer qtfb allocates in response. The
  client is inlined directly in `hello-eink.c` rather than split into
  library files, so the wire format is visible in one place.
- **Refresh-mode pacing** (chapter 4) -- UFAST partial updates while a
  finger drags the square, a CONTENT partial to settle once it lifts, and
  checked sends throughout, because a closed window turns a blind `send()`
  into a permanent hang.
- **Touch input via evdev** (chapter 5) -- qtfb does not forward touch
  reliably, so the app reads `/dev/input/eventN` directly, picks the touch
  node by name (`_mt` / `cyttsp`), and un-mirrors the Y axis the panel
  reports.
- **A clean exit** (chapter 6) -- a tap in the top-right corner, or an
  approximation of the OS top-swipe close gesture, triggers a deghost
  ritual (full black, full white, each with a forced full refresh) before
  the process exits, so the screen doesn't wait on the process to actually
  disappear before it looks clean.

## Build

Requires either an `arm-linux-gnueabihf-gcc` toolchain or
[Zig](https://ziglang.org/) (verified against 0.16.0) on your host.

```
./build.sh
```

This produces a single `hello-eink` binary with **zero** compiler warnings
under `-Wall -Wextra`.

## Deploy

Requires vellum/xovi/AppLoad already installed on the device (see chapter 2)
and SSH access configured.

```
HOST=your-ssh-alias ./deploy.sh
```

This copies `hello-eink` and `external.manifest.json` to
`/home/root/xovi/exthome/appload/hello-eink/` and restarts `xochitl`.

## Run

After the restart, a "Hello E-Ink" tile appears in the normal xochitl home
screen alongside your notebooks. Tap it.

## What to expect on screen

A white page appears with a 4px black border around the full page edge and
a 200x200 black square centered on it. Touch and drag anywhere on the
square (or off it -- the square jumps to your finger) and it follows your
finger in real time, redrawing with fast, slightly ghosty UFAST updates.
Lift your finger and the square settles with one crisp, ghost-free CONTENT
update. Tap the top-right corner, or swipe down from the very top edge, to
exit: the screen briefly goes solid black, then solid white, before the app
closes and you're dropped back to the xochitl home screen with a clean
panel.

## Guide chapters

- `docs/01-the-display.md` -- why there's no `/dev/fb0` shortcut
- `docs/02-the-stack.md` -- vellum/xovi/AppLoad/qtfb and what each does
- `docs/03-qtfb-protocol.md` -- the socket/shm wire format this app speaks
- `docs/04-pacing-laws.md` -- refresh modes, checked sends, drag pacing
- `docs/05-touch-and-gestures.md` -- evdev, axis mirroring, gesture detection
- `docs/06-exit-and-deghost.md` -- why a clean exit needs a deghost ritual
