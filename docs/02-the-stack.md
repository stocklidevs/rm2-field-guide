# Chapter 2: The Homebrew Stack

Chapter 1 established the destination: get your pixels drawn by xochitl's
own live software TCON, via an extension called qtfb, instead of fighting it.
This chapter covers the four pieces of homebrew tooling that get you there,
what each one is actually responsible for, and the operational reality of
running unsigned code inside a vendor process that updates itself out from
under you.

## The four pieces

### vellum — the installer and manager

vellum is the entry point. It's the tool you run (from a host machine, over
SSH, or self-hosted on-device depending on version) to install and manage
the rest of the stack — fetching xovi, AppLoad, and qtfb, laying them down
in the right locations, and giving you commands to add, remove, and inspect
installed AppLoad apps. Think of it as the package manager for this whole
homebrew layer: you don't hand-copy xovi binaries around, you tell vellum to
install/uninstall and it does the file placement and bookkeeping. It's also
your rollback path — `vellum self uninstall --all` (or the equivalent in
your installed version) is the "put the device back to stock" command worth
knowing before you start experimenting.

### xovi — the runtime extension injector

xovi is the mechanism that actually gets non-reMarkable code running inside
the xochitl process. It works as a runtime injector: it loads "extensions"
(shared objects) into the running xochitl binary, giving them the ability to
hook and extend xochitl's behavior from inside its own address space. AppLoad
and qtfb, described below, are both xovi extensions — they don't exist
without xovi having injected them first.

The detail that matters most operationally: **xovi's injection is
tmpfs-based and non-persistent by design.** It doesn't patch xochitl's binary
on disk, and it doesn't install a systemd unit that survives a reboot on its
own. Every time xochitl restarts — a device reboot, a crash, an OS update
that replaces the binary — xovi's hooks are gone until something re-injects
them. This is a deliberate safety property (a bad extension can't
permanently brick your launcher path — worst case, reboot and you're back to
stock xochitl) but it means "persistence" is not something xovi gives you
for free. That's tripletap's job, covered below.

### AppLoad — the launcher extension

AppLoad is itself an xovi extension, and it's the one that makes "installing
an app" mean something. It hooks into xochitl's UI layer so that your
installed apps appear as tiles inside the *normal* xochitl interface — the
same screen you'd see your notebooks and PDFs on — rather than requiring you
to SSH in and launch a binary by hand every time. Tap the tile, AppLoad
launches your app's process according to its manifest, and (depending on the
manifest's `qtfb` flag) either lets it draw through Qt/QML in the normal
windowed way or hands it off to qtfb for a full native framebuffer surface.

An AppLoad app is a directory, not a single file. It lives at:

```
/home/root/xovi/exthome/appload/<app-id>/
```

and at minimum contains:

- **`external.manifest.json`** — the manifest AppLoad reads to know how to
  launch your app. Key fields:
  - `name` — display name shown on the launcher tile.
  - `application` — **absolute path** to the binary or script to execute.
  - `workingDirectory` — cwd AppLoad sets before exec'ing your app.
  - `environment` — a JSON object of extra environment variables (`{}` if
    none). This is where `QTFB_KEY` and similar get passed through, and
    where you'd inject something like `LD_PRELOAD` for a shim.
  - `args` — a JSON array of command-line arguments.
  - `qtfb` — `true` to get a qtfb framebuffer surface (native pixel/socket
    access, chapter 3); omit or `false` for a Qt/QML-rendered app instead.
  - `aspectRatio` — `"original"` is the usual choice; preserves the panel's
    native aspect ratio rather than letting the compositor letterbox or
    stretch.
  - `disablesWindowedMode` — `true` for apps that want the full screen and
    don't want to participate in xochitl's normal windowing chrome.
- **`icon.png`** — the launcher tile artwork.
- Your actual binary and any assets it needs (fonts, raw frame data, shell
  scripts) — anything referenced by `application`/`args` above, plus
  whatever the app reads from `workingDirectory` at runtime.

A minimal manifest for a native qtfb app looks like:

```json
{
  "name": "My QTFB App",
  "application": "/home/root/xovi/exthome/appload/my-app/my-app",
  "workingDirectory": "/home/root/xovi/exthome/appload/my-app",
  "environment": {},
  "args": [],
  "qtfb": true,
  "aspectRatio": "original",
  "disablesWindowedMode": true
}
```

After installing or updating an app's files on-device, xochitl needs a
restart to rescan the AppLoad directory and pick up new/changed manifests —
see chapter 7 for the exact command.

### qtfb — the framebuffer server extension

qtfb is the third xovi extension, and the one this guide's protocol chapter
(chapter 3) is entirely about. It exposes a Unix socket
(`/tmp/qtfb.sock`) plus POSIX shared memory: your external process connects,
negotiates a framebuffer, and gets an `mmap`'d region of shared memory it can
write pixels into directly, with socket messages used to tell qtfb when and
how to push those pixels to the panel (which, under the hood, still goes
through xochitl's real waveform-computing TCON thread from chapter 1). This
is what "AppLoad app with `qtfb: true`" actually connects you to.

### tripletap — the persistence service

Because xovi's injection is deliberately non-persistent (see above), you
need *something* to redo that injection every time xochitl restarts —
otherwise a routine reboot silently reverts your device to stock behavior
and every AppLoad tile just vanishes. **tripletap** is a persistent systemd
service installed alongside the rest of the stack that watches for a
specific physical gesture — **three power-button presses** — and, on
detecting it, re-runs the xovi injection sequence. Practically: after any
reboot or OS update, you press the power button three times in quick
succession, wait a moment, and the whole stack (xovi → AppLoad → qtfb) comes
back up.

This is worth internalizing as normal operation, not a workaround: **OS
updates knock the stack over.** reMarkable ships an update, the device
reboots into stock xochitl with no extensions loaded, and your AppLoad tiles
are gone until you do the three-tap revival. If you're demoing a device or
relying on it running unattended, build the three-tap step into your
checklist.

## Install pointers

This guide does not vendor or mirror any of asivery's code, for the obvious
reason that it moves and gets patched independently of anything written
here. To get vellum, xovi, AppLoad, and qtfb, search **"asivery xovi
appload qtfb"** on GitHub and follow the install instructions in those
repositories directly. Treat this chapter as "what the pieces do and how
they fit together" — treat asivery's repos as the source of truth for "how
to actually get bits onto the device this week."

## Warranty and support reality

Be plain with yourself about what this is: unsigned code injected into a
vendor process, on a device whose vendor did not design for that. A few
concrete consequences worth accepting up front:

- **This is not vendor-supported.** If reMarkable support gets involved for
  an unrelated hardware issue, don't expect them to help debug a device with
  a third-party extension stack loaded, and be prepared for "reset to
  factory" to be the first troubleshooting step they suggest.
- **OS updates are the recurring maintenance cost.** Every update is a
  chance that xovi, AppLoad, or qtfb's extension ABI assumptions no longer
  match the new xochitl build. Sometimes it's fine and a three-tap revival
  is all you need; sometimes an extension needs an update of its own before
  it works again. Don't auto-update a device you depend on without checking
  compatibility first.
- **It's tmpfs-based specifically because bricking is the risk being
  managed.** A crash in your AppLoad app, or even a badly behaved qtfb
  client, generally costs you a reboot, not a bricked device — because
  nothing here modifies xochitl's on-disk binary. That said, "generally"
  is doing some work in that sentence; back up anything on the device you
  can't stand to lose.

## Lifecycle facts your app needs to know

Two facts about how your app's window lifecycle actually works are easy to
get wrong and will cost you a debugging session if you assume the desktop-GUI
mental model:

**The window's X/close button does not signal your process.** When the user
taps the close affordance on your app's window chrome, the compositor simply
*stops reading from your qtfb socket*. Nothing is sent to your process —
no SIGTERM, no socket-close, nothing your app can `select()` on directly.
Your process will happily keep running, computing frames and calling
`send()` into a socket nobody's draining, until the kernel socket buffer
fills and that `send()` call blocks. This is exactly why chapter 3's
send-timeout trick exists: **you detect "the user closed my window" by
noticing your own send blocked past a timeout**, not by receiving any
explicit signal. Design for this from the start rather than treating it as
an edge case.

**The OS-level close gesture (swipe down from the top edge) tears the window
down and *may* deliver SIGTERM** — but "may" is the operative word; don't
build your only cleanup path around catching a signal that isn't guaranteed
to arrive in every version/configuration of the stack. Combine a SIGTERM
handler (for when you get lucky) with the send-timeout detection above (for
when you don't), and additionally **design your own in-app exit
affordance** — a visible on-screen button or gesture your app itself
provides — so the user (and you, while testing) always has a reliable way to
ask your process to shut down cleanly, independent of whatever the
compositor does or doesn't tell you.

## Traps

- **Assuming xovi persists like a normal daemon.** It's intentionally
  tmpfs/non-persistent — every xochitl restart wipes it. tripletap exists
  specifically to paper over this; don't be surprised when a stock reboot
  "uninstalls" your whole stack.
- **Forgetting the three-tap revival after an OS update.** This isn't a bug
  in your app — it's the expected state after any update, and it's the
  first thing to check when a previously-working device shows no AppLoad
  tiles.
- **Treating the manifest's `application` path as anything but absolute.**
  AppLoad execs it directly; relative paths and `$PATH` lookups are not
  part of this contract.
- **Forgetting to restart xochitl after changing manifest files on-device.**
  AppLoad rescans its directory at xochitl start, not on a timer or a
  filesystem watch.
- **Relying on the window-close button to reach your process.** It doesn't
  send you anything — the compositor just stops reading. If your only exit
  path is "detect socket close," you'll hang forever. Build the send-timeout
  detection from chapter 3 and your own in-app exit button, don't rely on
  SIGTERM alone.
- **Vendoring asivery's repos into this guide (or your own fork) instead of
  tracking upstream.** These tools are actively maintained and patched;
  pointing at the live repository is more reliable than any snapshot you'd
  bundle here.
