# Chapter 7: Toolchain and Deploy

Everything so far has been architecture and protocol. This chapter is the
mechanics: how to actually compile something that runs on the rM2's ARM CPU
from a normal desktop machine, how to preview your rendering before wasting a
deploy cycle, and how to get bits onto the device and running without
tripping over a handful of very specific, very avoidable footguns.

## Cross-compiling with zig

The rM2 runs on an ARM Cortex-A7 (armv7, hard-float). Setting up a
traditional `arm-linux-gnueabihf-gcc` cross toolchain from scratch is real
work — sysroots, multilib, the works. **zig's C compiler frontend
(`zig cc`) sidesteps all of it**: zig ships with clang plus prebuilt
libc/sysroot support for a long list of targets, so cross-compiling is just
picking the right `-target` triple. No apt package, no manually built
toolchain, no sysroot management.

For a binary that dynamically links against the device's own glibc (the
normal, recommended choice — it matches what's already on the device and
keeps your binary small):

```sh
zig cc -target arm-linux-gnueabihf -std=c11 -O2 -Wall -Wextra \
    app.c -o app -lrt -lm
```

- `-lrt` — needed for `shm_open`/`shm_unlink` (POSIX shared memory), which
  you'll use constantly against qtfb (chapter 3).
- `-lm` — needed if you touch `libm` functions (trig, `sqrt`, etc. — common
  in anything doing waveform/animation math).
- `-std=c11 -O2 -Wall -Wextra` isn't required by the target, just good
  hygiene — enable the warnings, you want them on an architecture you can't
  easily attach a debugger to.

If you want a **standalone/static binary** — no dependency on the device's
glibc version matching your build's assumptions, useful if you're
distributing to devices you don't control the OS version of, or building
against swtcon (chapter 1) outside of xochitl's environment — switch to the
musl target instead:

```sh
zig cc -target arm-linux-musleabihf -std=c11 -O2 -Wall -Wextra \
    app.c -o app -lrt -lm -static
```

musl statically links cleanly in a way glibc resists; expect a larger binary
in exchange for zero runtime dependency on what's installed on the device.

### Cache directories

zig's default cache locations aren't always writable or predictable across
CI/dev machines. Pin them explicitly to somewhere you know is writable:

```sh
export ZIG_GLOBAL_CACHE_DIR="$HOME/.cache/zig-global"
export ZIG_LOCAL_CACHE_DIR="$HOME/.cache/zig-local"
```

Do this once in your shell profile or build script rather than debugging a
mysterious permissions error mid-build.

## Go: it just works

If you're writing your app in Go instead of C, cross-compilation is built
into the toolchain — no extra install:

```sh
GOOS=linux GOARCH=arm GOARM=7 go build -o app .
```

`GOARM=7` targets the armv7 instruction set family the rM2's Cortex-A7
implements (as opposed to the default which assumes a more conservative
ARM baseline). No cgo complications as long as you're not linking against
qtfb's C headers directly — if you do want to call into the C protocol
code from chapter 3 via cgo, you'll need `CGO_ENABLED=1` and a configured
C cross-compiler (zig cc works as `CC` here too), which reintroduces most of
the C cross-compile concerns above.

## Host-preview pattern: review before you deploy

The single highest-leverage habit for developing against this device is
**never deploying blind**. A deploy-and-look-at-the-panel loop over SSH is
slow (device restart, three-tap revival after certain failures, waveform
settle time) and the panel itself is a bad debugging surface — ghosting and
grayscale make subtle layout bugs hard to spot.

Instead, structure your rendering code so the device-specific parts (the
qtfb socket/shm calls from chapter 3) are cleanly separated behind an
`#ifdef`, and provide a **desktop-buildable `main()`** that renders the
exact same drawing calls into a plain `malloc`'d buffer and writes it out as
a PGM (a trivially simple grayscale image format — no library dependency,
a five-line writer):

```c
#ifdef RM2_DEVICE
#include "qtfb-client.h"
#endif

static uint8_t canvas[1404 * 1872]; /* one byte per pixel, grayscale */

void render_frame(uint8_t* buf, int width, int height, /* ...your state... */);

#ifdef RM2_DEVICE
int main(void) {
    struct qtfb_client client;
    /* ...qtfb_client_open, render_frame into client->shm, send updates... */
}
#else
int main(void) {
    render_frame(canvas, 1404, 1872 /*, ... */);
    FILE* f = fopen("preview.pgm", "wb");
    fprintf(f, "P5\n1404 1872\n255\n");
    fwrite(canvas, 1, sizeof(canvas), f);
    fclose(f);
    return 0;
}
#endif
```

Build the desktop variant natively (`cc preview.c -o preview`, no
cross-compilation needed), run it, open `preview.pgm` in any image viewer,
and iterate on layout, text placement, and composition entirely on your
desktop machine at normal edit-compile-run speed. Only cross-compile and
push to the device once the static layout looks right — save the device
loop for the things you genuinely can only verify there: refresh-mode
quality, timing, touch input, waveform ghosting behavior.

## Deploying over SSH

### Enabling SSH

- **USB is always available**, no setup required: connect via USB and the
  device answers SSH at `10.11.99.1` (root, using the password shown in the
  device's own Settings > About screen, or an installed SSH key).
- **WiFi SSH is opt-in** and goes through reMarkable's own official
  mechanism rather than a homebrew patch: touch the marker file
  `/home/root/.config/remarkable/rm_enable_ssh_wifi_marker` into existence
  and enable the `dropbear-wlan.socket` systemd socket unit. Once set, SSH
  is reachable at whatever address the device has on your WiFi network (a
  static DHCP reservation or `remarkable.local`, if your network resolves
  mDNS, saves you from IP drift).

### Copying directories: tar-pipe, not scp -r

`scp -r` works but is slow and fussy about permissions/symlinks on this
BusyBox-flavored environment. A tar pipe over SSH is faster and more
predictable for pushing a whole AppLoad app directory at once:

```sh
tar -cf - my-app-dir | ssh root@10.11.99.1 "tar -xf - -C /home/root/xovi/exthome/appload"
```

**On Windows, pipe this through `cmd.exe`, not PowerShell.** PowerShell's
pipeline is object-based and text-oriented by default; piping raw binary tar
data through a PowerShell `|` corrupts it (encoding translation, line-ending
mangling) in ways that are invisible until the untarring fails on the far
end. Route the same command through `cmd /c` instead:

```
cmd /c "tar -cf - my-app-dir | ssh root@10.11.99.1 ""tar -xf - -C /home/root/xovi/exthome/appload"""
```

This is one of those facts that costs a confused hour the first time and is
obvious forever after: **any binary data pipe headed to or from the device
from a Windows dev machine goes through `cmd.exe`, not PowerShell.**

### Updating a running app's binary: the "text file busy" trap

If your AppLoad app is currently running and you try to overwrite its
binary in place — same filename, `scp`/tar over the top of it — the write
fails with `Text file busy`. Linux won't let you overwrite the inode backing
a currently-executing process's mapped text segment via a direct
open-and-truncate.

The fix is the standard Unix pattern of upload-then-rename:

```sh
# upload to a different name
scp app root@10.11.99.1:/home/root/xovi/exthome/appload/my-app/app.new
# then, over ssh, atomically replace it
ssh root@10.11.99.1 "mv /home/root/xovi/exthome/appload/my-app/app.new /home/root/xovi/exthome/appload/my-app/app"
```

`mv` (a rename, on the same filesystem) doesn't touch the inode the running
process has open — it just repoints the directory entry. The **currently
running process keeps executing off the old inode** undisturbed, and the
new binary takes effect the **next time the app is launched**, not
immediately. This means you don't need to kill your app before updating it,
but you do need to relaunch it (close and reopen the AppLoad tile) to
actually run the new code.

### Restarting xochitl to pick up manifest changes

Adding a new AppLoad app, or changing an existing `external.manifest.json`,
requires xochitl to rescan the AppLoad directory — which it does at
startup, not continuously:

```sh
ssh root@10.11.99.1 "systemctl restart xochitl"
```

Expect the device screen to go through its normal boot/restart sequence.
This is also frequently the fastest recovery step when an app is misbehaving
badly enough to wedge the launcher UI.

## Logging: your only debugger

There is no attached debugger, no interactive REPL, and no convenient way to
`printf`-to-a-visible-console on this device — the panel is your app's
output surface, not a terminal. **Write a log file under `/home/root` and
tail it over SSH.** This is not a nice-to-have; it is the only visibility
you will have into what your process did between "I deployed it" and
"nothing happened."

A minimal pattern, appended to consistently from every code path that could
fail silently (socket errors, `mmap` failures, unexpected message types):

```c
static void log_line(const char* fmt, ...) {
    FILE* f = fopen("/home/root/my-app/my-app.log", "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}
```

Then, from your dev machine:

```sh
ssh root@10.11.99.1 "tail -f /home/root/my-app/my-app.log"
```

Log the boring things too — "connected to qtfb", "got shm_size=N",
"send timed out, exiting" — not just errors. When something goes wrong on
device, the log's *last line before it went quiet* is usually the entire
diagnosis.

## Traps

- **Trying to hand-roll a gcc cross toolchain before trying `zig cc`.** It's
  almost always unnecessary work; zig's prebuilt target support covers
  `arm-linux-gnueabihf` and `arm-linux-musleabihf` out of the box.
- **Forgetting `-lrt`.** Any code touching `shm_open`/`shm_unlink` for qtfb
  (chapter 3) fails to link without it, and the linker error doesn't always
  make the missing flag obvious at a glance.
- **Skipping the host-preview step and iterating layout directly on
  device.** Every iteration costs a deploy, a restart or relaunch, and a
  squint at ghosty grayscale output. A PGM viewer on your desktop is faster
  by an order of magnitude for anything that isn't refresh-mode/timing
  specific.
- **Piping tar (or any binary transfer) through PowerShell on Windows.**
  It silently corrupts the stream. Use `cmd /c` for the pipe instead.
- **Overwriting a running app's binary by the same filename.** You'll hit
  `Text file busy`. Upload as `.new`, then `mv` over it — the running
  process is unaffected, the new binary takes effect on next launch.
- **Expecting a manifest change to take effect without restarting
  xochitl.** AppLoad scans its directory at xochitl startup; there's no
  live-reload.
- **Not logging until something's already broken.** Add logging from the
  first version of the app, not after the first mysterious failure — you
  can't retroactively see what a silent crash was doing.
