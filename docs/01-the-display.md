# Chapter 1: The Display Nobody Drives Directly

If you come to the reMarkable 2 from any other embedded Linux device, your
first instinct will be to find `/dev/fb0`, `mmap` it, write some pixels, and
watch them appear. On the rM2, this instinct will cost you an afternoon.
Nothing will happen. Not "the wrong pixels appear" — nothing. The screen sits
there, inert, while your program insists it succeeded.

This chapter explains why, because the reason shapes every decision in the
rest of this guide. It is not a driver bug. It is the architecture.

## There is no EPDC

Most e-ink devices — Kindles, Kobos, the reMarkable 1 — have a dedicated
hardware block called an EPDC (Electrophoretic Display Controller). You hand
it a framebuffer and a waveform mode, and the silicon does the rest: it reads
your pixel buffer, looks up the correct multi-frame voltage sequence for each
pixel's grayscale transition, and streams that sequence to the panel over
time, entirely off the CPU. The EPDC *is* the e-ink driver.

The reMarkable 2 has no EPDC. reMarkable removed it to cut cost and board
complexity. In its place there is a **software TCON** (timing controller): a
thread running inside the `xochitl` process that does, in software, on the
CPU, everything the EPDC used to do in hardware. It computes the waveform —
the sequence of voltage frames needed to flip each pixel from its current
optical state to its target state — and streams the resulting drive frames
out over LCDIF, the low-level parallel display interface that talks directly
to the panel's row/column drivers.

This is the single fact that explains almost every weird thing you'll
encounter building for this device. There is no controller waiting for a
"framebuffer" in the conventional sense. There is a *process* — xochitl —
computing waveforms in real time and pushing already-sequenced drive frames
to the hardware. If xochitl (or whatever has taken over its TCON duties) is
not running that loop, the panel does not update, full stop.

## What `/dev/fb0` actually is

Run this on a stock rM2:

```
$ cat /sys/class/graphics/fb0/virtual_size
260,23936
$ cat /sys/class/graphics/fb0/bits_per_pixel
32
```

260×23936 at 32bpp is not a 1404×1872 e-ink panel by any reading. It doesn't
match the panel's resolution, aspect ratio, or bit depth. That's because it
isn't a pixel framebuffer at all — it's the **raw drive-frame interface**
into the software TCON. Each "row" in that address space is not a row of
on-screen pixels; it's a slice of the low-level signal format LCDIF expects,
already shaped for the panel's driving electronics, waveform stage included.

Writing conventional RGB or grayscale pixel data into `/dev/fb0` is writing
noise into a format that isn't pixels. Sometimes you'll see garbage flicker
across a corner of the screen from a stray write; usually you'll see nothing
at all, because the TCON thread owns the real update path and your write
just sits in a mapping nobody is consuming as a framebuffer. This is the trap
that eats a beginner's first day: `fb0` *exists*, it *mmaps successfully*, it
even has a plausible-looking size — and it is not the interface you want.

## Why e-ink needs choreography, not a memcpy

Even if you found the "real" pixel buffer, a single `memcpy` still wouldn't
be enough. E-ink pixels are physically bistable — microcapsules of charged
black and white particles that hold their position without power. Flipping
one from black to white (or through a gray level) means physically migrating
those particles, and that takes a **sequence** of voltage pulses over
multiple frames, not one instantaneous write. This sequence is the
"waveform," and it is:

- **Multi-frame.** A single transition might take anywhere from 1–2 frames
  (fast, low-quality "ghosty" modes) to 8+ frames (slow, high-quality modes
  with minimal ghosting).
- **Transition-dependent.** The correct voltage sequence depends on both the
  pixel's current optical state and its target state — white-to-black is a
  different waveform than light-gray-to-black.
- **Temperature-dependent.** Particle mobility in the e-ink layer changes
  with panel temperature, so the waveform tables are indexed by temperature
  range as well. A cold device needs longer/stronger pulses than a warm one.

This is exactly the job the (missing) EPDC used to do in hardware, and it's
exactly what the software TCON thread inside xochitl does instead: for every
requested update it looks up the right waveform table entry per pixel
transition, per temperature band, and emits the resulting frame sequence
down LCDIF. There is no way to shortcut this by writing "final" pixel values
somewhere — whatever you use has to go through something that performs this
choreography for you.

## The rm2fb era, and why it's dead

The original homebrew answer, still referenced all over the community, was
**rm2fb** (part of the toltec / Eeems-era rM2 jailbreak toolchain). rm2fb
hooked directly into xochitl's private TCON internals — the actual C++
functions and data structures inside the xochitl binary that drive the
waveform engine — by hardcoding their addresses for a specific xochitl
version. It then exposed a conventional `/dev/fb0`-shaped shim that other
programs could write pixels to normally, with rm2fb translating those writes
into calls against xochitl's real TCON code.

This worked, and worked well, for years. It is also exactly as fragile as it
sounds: every reMarkable OS update that touched xochitl's binary layout
could — and eventually did — shift those addresses. rm2fb needed a matching
update for every supported xochitl version, and reMarkable's OS updates
stopped waiting around. Past OS 3.4-ish, no maintained address map exists for
rm2fb's hooks. If you find rm2fb install instructions today, treat them as a
historical document, not a plan: expect it to not function on any current
firmware, and expect no compatible fix to arrive, because you'd be reverse
engineering a moving private ABI every few months forever.

## The from-scratch alternative: timower's swtcon

There is a second path, more ambitious and more honest about what it's
doing: **timower's `rm2-stuff`** repository contains a from-scratch,
open-source software TCON implementation (`swtcon`) that does not hook
xochitl at all. Instead of parasitizing xochitl's private waveform code, it
reimplements the waveform computation and LCDIF frame streaming
independently, meaning it can run *without xochitl* — a genuinely Qt-less
path to driving the panel.

This is the right foundation if your goal is a minimal, xochitl-free
appliance: boot straight to your own process, no Qt, no launcher UI, nothing
borrowed from reMarkable's stack. But go in with your eyes open about the
tradeoffs:

- **Waveform quality is a research problem.** reMarkable's official waveform
  tables are not public; an independent implementation is necessarily an
  approximation, tuned by observation. Expect more ghosting and flicker
  variance than the stock experience, especially in corner cases (extreme
  temperatures, rapid transition sequences).
- **Panel safety is not guaranteed.** Wrong waveform timing or voltage
  sequencing on e-ink panels isn't just cosmetically bad — sustained
  incorrect drive patterns can physically stress or degrade the panel. This
  is a "know what you're doing, and expect some risk" project, not a drop-in
  library.
- **You lose xochitl's UI entirely**, along with anything else that depends
  on it being alive (notifications, the stock reading/writing app, etc.),
  unless you specifically architect around that.

For most builders, this is a fascinating and valuable project to study, but
not the path of least resistance for shipping an app.

## The practical modern path: qtfb inside xochitl

The path this guide focuses on for chapters 2 onward sidesteps both problems
by not fighting xochitl at all. Instead of hooking its internals (rm2fb) or
replacing it (swtcon), the modern homebrew stack runs **inside** xochitl as
a loaded extension, using xochitl's *own* live TCON thread to do the
waveform work it already knows how to do correctly. The extension —
**qtfb** — exposes a stable, versioned socket protocol that external
processes connect to, hand pixel data over via shared memory, and request
updates through. xochitl keeps doing what it does best (running the real,
correct, temperature-compensated waveform engine); your app just gets a
socket and a slab of shared memory instead of a raw `/dev/fb0`.

This is why the rest of this guide is built around **xovi** (the extension
loader that gets qtfb running inside xochitl in the first place) and the
**qtfb protocol** (chapter 3) rather than either of the lower-level
approaches described above. It gets you real waveform quality, for free,
without reverse-engineering a private ABI that reMarkable can and will break
on the next OS update.

## Traps

- **`/dev/fb0` "working" is a false positive.** It mmaps, it accepts writes,
  it reports a size — and none of that means it's a pixel framebuffer. Its
  260×23936@32bpp geometry doesn't match the panel and is your tell that
  you're looking at the raw software-TCON drive-frame interface, not
  pixels.
- **A single pixel write is never enough.** Even with a correct pixel
  target, e-ink needs a waveform (a temperature- and transition-dependent
  multi-frame voltage sequence) to actually move the particles. There is no
  layer in this stack where "just memcpy the final image" is the whole
  story — something downstream (xochitl's TCON, or your own swtcon) has to
  synthesize that sequence.
- **rm2fb is dead weight for anything beyond OS 3.4-ish.** Its hooks are
  addresses inside a specific xochitl binary. Don't spend time debugging an
  rm2fb install on current firmware; there is no version-matched build
  waiting to be found.
- **swtcon is a real option but not a free one.** It buys you a Qt-less
  device at the cost of taking on waveform-quality tuning and panel-safety
  risk yourself. Choose it deliberately, not by default.
- **The stack in this guide (qtfb via xovi) works *with* xochitl, not
  around it.** That's a feature: you inherit xochitl's correct waveform
  engine instead of reimplementing or reverse-engineering it.
