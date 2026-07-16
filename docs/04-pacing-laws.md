# Chapter 4: The Pacing Laws

The reMarkable 2's E Ink panel is not a display you push frames to. It is a
chemical process you negotiate with. Every other chapter in this guide is
about getting pixels onto the panel at all; this one is about the invisible
clock that runs underneath everything you draw, and the four laws that will
cost you days if you discover them by accident instead of by reading this
page first.

The laws below were not derived from a datasheet. They were extracted from
a shipping app — a chess engine with a hand-rolled UI, engine-reply
animations, and a battle-cutscene system — after multiple rounds of "this
looked perfect in the preview build and then fell apart on the device."
Every war story here is real and every fix is the one that actually shipped.

## The waveform is the animation engine, not a color depth setting

qtfb (and the xochitl framebuffer protocol underneath it) lets you pick a
*refresh mode* — sometimes called a waveform — per update. This is not a
quality slider. Each mode is a fundamentally different physical process for
flipping the panel's electrophoretic particles, and each one has a
different relationship with *time* and *motion* that no amount of pixel-level
correctness will paper over.

As observed on-device, in decreasing order of how "twitchy" they read:

- **UFAST** — a fast, near-binary waveform. This is the *only* mode that
  renders a sequence of frames as motion. Everything else either coalesces
  frames into a single jump or is too slow to use for anything that repeats.
  The cost: UFAST leaves ghosting residue behind, especially on anything
  that isn't close to pure black/white content.
- **FAST** — coalesces updates aggressively. If you send a piece walking
  square to square in FAST, you do not see a piece walking; you see it
  teleport from source to destination, because the compositor merged the
  intermediate frames into the region's next real refresh. Do not use FAST
  for anything you want perceived as motion.
- **CONTENT** — the high-quality settle. Slower, but this is what makes an
  update look *crisp* — full grayscale precision, no residue, the visual
  equivalent of the panel exhaling. This is your "the animation is over,
  here is the truth" mode.
- **ANIMATE / UI** — situational system modes intended for OS-level use
  (menus, keyboard). They exist, but in an AppLoad/qtfb app you will get
  more predictable results treating UFAST and CONTENT as your two real
  tools and reaching for the others only if you have a specific, tested
  reason to.

**The recipe that actually works:** drive motion in UFAST, frame after
frame, then the instant motion stops, send one CONTENT partial over the
same region. UFAST gets you the illusion of movement; CONTENT wipes the
ghost trail UFAST left behind and hands the user a clean, final image. An
app that only ever does one or the other is either smeared with ghosts
forever, or too slow to feel alive. You need both, in that order, every
time.

## The pixel budget

The panel's update pipeline has a throughput ceiling. Sustained region
updates beyond roughly **3-4 megapixels per second** back the pipeline up —
not visibly at first, but see Law 2 below for what "backed up" costs you
later in the session.

Do the arithmetic before you design an animation, not after it ships
laggy:

- A full reMarkable 2 page is 1404×1872 = ~2.63 megapixels. Sending that
  region at even 2 updates/second is already ~5.3 Mpx/s — over budget on
  its own.
- A chessboard occupying roughly 720×720 px is ~0.52 Mpx. At 8 frames/second
  (a brisk animation cadence) that's ~4.15 Mpx/s — right at the edge.
  Drop to 6 fps (~3.1 Mpx/s) and you have headroom.
- A single 90×90 px board square is ~0.008 Mpx. You can flicker a highlight
  on one square dozens of times a second and never come close to the
  ceiling — which is exactly why the working chess UI redraws *squares*,
  not boards, for anything that repeats.
- A quarter-screen cutscene panel (~700×470 px, ~0.33 Mpx) at 12 fps is
  ~3.9 Mpx/s. Still tight. This is why full-screen "battle arena" animation
  in the reference app was capped at 10 frames per reel — headroom matters
  more than frame count once you're paying per-pixel.

The rule of thumb: **shrink the region before you add frames.** A small
region can afford a high frame rate; a large region cannot, no matter how
elegant the animation.

## Law: same-region updates faster than ~200ms apart get coalesced

The compositor treats a rapid run of partial updates to the *same screen
region* as noise to be collapsed, not as a filmstrip to be played. If two
updates to the same rectangle arrive less than roughly 200ms apart, the
earlier one may simply never reach the panel — the compositor merges it
into the next one and only the last frame in the burst is ever rendered.

**War story:** an early build of the chess app's capture animation played
a 20-frame battle sequence to what was, physically, an empty theater. The
code was correct, the frames were correct, the region was correct — and
the panel showed nothing but the final frame, because the sequence ran at
roughly 60-80ms per frame, comfortably inside the coalescing window. Slowing
the same sequence down to **250ms per frame** — outside the ~200ms window —
made every frame visible for the first time. No code changed except the
delay between sends.

The lesson generalizes: if an animation you are *certain* is executing
frame-by-frame appears to do nothing, or appears to skip straight to the
end, check your per-frame interval against the ~200ms coalescing floor
before you suspect anything else.

## Law: the update queue backs up invisibly across a session

This is the law that costs the most debugging time, because its symptom
shows up minutes after its cause. The compositor's UFAST partial-update
queue is not infinitely drained in real time; under sustained load it
backs up, silently, with no error, no dropped frame, no log line. The only
symptom is that everything gets slower — a little at a time, across the
whole session — until it doesn't.

**War story:** in the reference chess app, the delay between the player's
tap and the engine's visible reply crept from **590ms at the start of a
game to 8.4 seconds forty moves later** — over a 14x slowdown, with
nothing in the code changing move to move. The fix that confirmed the
diagnosis: sending a single CONTENT partial over the full board snapped
the observed latency back down to roughly 340ms immediately. The queue
wasn't broken; it was *full*, and a quality settle is what drains it.

**Cure — settle discipline:**

1. **Footprint settle.** After every burst of fast (UFAST) updates, send
   one CONTENT partial over *just the affected region* — not the whole
   screen. A chess move only needs its own footprint (source square,
   destination square, any captured/castling square) settled, not the
   entire board. This one habit, applied after every player move in the
   reference app, was enough on its own to keep per-move latency flat for
   the rest of the game.
2. **Ration full-surface settles.** Don't CONTENT-settle the whole screen
   after every action — that reintroduces the "nervous redraw" feel
   (see Chapter 6) and costs more pixel budget than you need. Instead, run
   a full-surface settle on a schedule: every Nth action (the reference
   app used a counter that forced a big settle every 8 moves), or
   reactively when measured latency crosses a threshold you've defined
   (the app also forced one whenever the previous settle round-trip
   exceeded 1200ms, treating that as a signal the queue was drifting).
3. **A background heartbeat settle is cheap insurance.** Even with
   per-move footprint settles, add an idle timer — e.g. a full-board
   CONTENT settle every 60 seconds if nothing else has triggered one — as
   a backstop against any code path that skipped its footprint settle.
4. **Instrument with timing logs from day one.** Log the wall-clock delay
   between "user acted" and "visible reply landed" from the very first
   build, before you have a lag problem. The degradation is smooth and
   gradual — by the time it's subjectively annoying, you're already deep
   in an 8-second queue and guessing at causes. A log line with a
   timestamp turns "the app feels laggy" into "latency crossed 2s at move
   17, right after we stopped sending footprint settles on captures" —
   an actionable bug, not a vibe.

## The deghost ritual

UFAST is fast because it's imprecise; it leaves the previous image's
"shadow" burned into the panel's optical state to some degree, and a
single flood-fill white pass does **not** fully lift the residue,
especially after video playback (dense grayscale content ghosts worse than
line art). If you leave the panel in this state when your app exits, the
reMarkable's home screen or the next app the user opens inherits your
ghosts, and they will (correctly) file it as a bug in whatever they see
next.

The ritual that actually clears the panel, run on app exit:

1. Fill the frame buffer black.
2. Send a **CONTENT** complete update, then request a full refresh.
3. Wait ~800ms for the refresh to physically finish.
4. Fill the frame buffer white.
5. Send a **CONTENT** complete update, then request a full refresh.
6. Wait ~1200ms for the refresh to physically finish.

Both passes must use CONTENT, not UFAST — you are relying on CONTENT's
full-precision waveform to actually move the panel's particles all the way
to their target state, not just approximate it. The black pass exists
specifically to overcorrect past the ghost before the white pass sets the
clean resting state — a single white pass on top of a ghosted UFAST image
tends to leave faint traces exactly where the previous content was densest.

Treat this as mandatory app-exit behavior, not a nice-to-have. A homebrew
AppLoad ecosystem is a shared panel across many launched apps; leaving
ghosts is a tax on every app that runs after yours.

## 1-bit assets: small, fast, and exactly what UFAST wants

UFAST is a near-binary waveform — it is already deciding "closer to black
or closer to white" per pixel under the hood, regardless of what precision
you hand it. This makes 1-bit source assets a very good fit, not a
compromise:

- Floyd-Steinberg dithered 1-bit frames survive UFAST rendering *better*
  than smooth grayscale does, because you're feeding the waveform data
  that's already shaped like its own internal representation.
- They're roughly **24x smaller** than an equivalent RGB888 asset (1 bit
  vs. 24 bits per pixel) — meaningful when you're shipping dozens of
  animation frames in an app bundle, and meaningful for the pixel budget
  in the previous section, since smaller assets decode and blit faster.
  Pack rows to bytes (8 pixels per byte, MSB-first is a common, simple
  convention) rather than storing one byte per pixel.
- Threshold your dithered source *before* pack time if you need clean line
  art with no stray midtones; Floyd-Steinberg naturally pushes midtones
  toward dark, which reads fine for line-art content but is worth knowing
  about if you're deriving a "silhouette" variant from the same source.

This doesn't mean CONTENT-mode surfaces should be 1-bit too. On-device
grayscale, antialiased text — rendered directly into the RGB888 surface at
runtime, e.g. via `stb_truetype` — looks excellent under a CONTENT settle,
because CONTENT has the precision budget to render the antialiasing
faithfully. Use 1-bit assets for things you intend to animate in UFAST;
use full grayscale for things you intend to settle in CONTENT.

## Design motion for the medium, not against it

Some kinds of on-screen motion read as intended on E Ink; some read as
noise no matter how well-implemented:

- **Drift, shimmer, and flicker read wonderfully.** Small-amplitude,
  small-region motion — a status indicator pulsing, a mist effect, a
  loading glyph alternating between two states — looks deliberate and
  atmospheric, because it stays within a region small enough for UFAST to
  render as genuine motion (see the pixel budget above) and the visual
  change per frame is subtle enough that residual ghosting doesn't read as
  wrong.
- **Large, high-contrast sweeps drag a visible shadow.** A large shape
  moving quickly across a big region — the exact thing that looks
  effortless on an LCD — smears on E Ink. The panel simply cannot flip
  that many pixels between two high-contrast states fast enough for the
  eye to read it as clean motion; it reads as a shape with a shadow
  trailing it.

Treat this as a design constraint, not a bug to engineer around: pick
motion vocabulary that suits the panel (small, atmospheric, localized)
for anything that repeats or lingers, and save large high-contrast
transitions for one-shot, full-screen moments where a moment of visible
"drag" reads as intentional weight rather than as a rendering defect (see
Chapter 6 for how the reference app used this distinction to design its
capture cutscenes).

## Don't double-flash: two sends of the same region, two different modes

A subtle variant of the coalescing law: if you send the *same region* twice
in immediate succession using *different* refresh modes, you cannot assume
both renders are visible. Depending on timing, the earlier send may never
be shown at all — the compositor can still be mid-flight on the first
waveform when the second request arrives and simply supersede it.

**War story:** an early build of the battle-cutscene capture flow sent a
region, then — defensively, "just to be safe" — sent a redundant settle
over the same region moments later. The visible result on-device was the
capture appearing to flash twice: not two intentional frames, but the
same content rendering, half-settling, and re-rendering. Removing the
redundant second send fixed it immediately. The instinct to "settle again,
just in case" is usually wrong — find the one call site that should own
the settle for a given region and let it own it alone.

---

## Traps checklist

- [ ] Are you using UFAST for anything you want perceived as *motion*, and
      CONTENT only for the final settle? (FAST and ANIMATE/UI are not a
      substitute for either.)
- [ ] Did you compute Mpx/s for your busiest animated region before
      picking a frame rate, and stay under ~3-4 Mpx/s?
- [ ] Is any repeating same-region update spaced *further apart* than
      ~200ms? If an animation "does nothing" or "jumps to the end,"
      suspect the ~200ms coalescing floor first.
- [ ] Does every burst of UFAST updates end with exactly one CONTENT
      footprint settle over the affected region — not zero, not two?
- [ ] Do you have a ration policy for full-surface settles (every Nth
      action, or latency-triggered) instead of either "never" or "every
      action"?
- [ ] Do you have a timing log from user-action to visible-reply, wired up
      from the start, so a creeping queue backup shows up as a number
      instead of a vibe?
- [ ] Does app exit run the full deghost ritual — black/CONTENT/full
      refresh/~800ms, then white/CONTENT/full refresh/~1200ms — not just a
      single white fill?
- [ ] Are your UFAST-animated assets 1-bit (dithered, packed to bytes)
      rather than full RGB888?
- [ ] Does your motion design favor small, localized drift/shimmer for
      anything repeating, reserving large high-contrast sweeps for rare,
      one-shot, full-screen moments?
- [ ] Is there exactly one call site responsible for settling any given
      screen region — no "defensive" duplicate settles that can race and
      double-flash?
