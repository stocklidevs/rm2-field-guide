# Chapter 6: The Doctrine — Calm Surfaces, Theatrical Page Turns

The previous two chapters are physics: what the panel and the input
devices actually do, measured, with numbers. This chapter is design
doctrine — the opinions that survived contact with an actual user playing
an actual app across many sessions, after several rounds of "this animates
beautifully in the preview build" followed by "this reads as broken on
the device."

The doctrine is best told through a single case study: a chess app we
built. It went through enough iterations of "the board should be alive"
failing, specifically and repeatedly, that the failures themselves became
the design rule. If you take one idea from this chapter, take this one:
**on E Ink, stillness is not the absence of design — it is the design.**

## What was tried, and failed, despite compiling perfectly

None of the following ideas were bad in the abstract. Every one of them
works on an LCD. Every one of them was implemented correctly, rendered the
intended pixels in the intended sequence, and still had to be ripped out
after playtesting, because e-ink turns polish into confusion in ways that
only show up with a real panel and a real user watching it.

**Pieces walking square-to-square.** The obvious, "juicy" way to animate a
chess move: interpolate the piece sprite smoothly from its origin square
to its destination square over several frames. On the device, this did
not read as a piece moving. It read as flicker — a burst of high-contrast
partial updates in a tight region, exactly the kind of large-sweep motion
Chapter 4 warns drags a visible shadow. Players didn't perceive "the piece
slid over there"; they perceived "the board flickered for a second and now
the piece is somewhere else," which is a worse experience than no
animation at all, because it looks like a rendering glitch rather than a
choreographed move.

**Attack and death animations alternating on one square.** Playing an
attacker sprite, then a victim-dying sprite, in the same board square in
sequence — a natural way to stage a capture without leaving the board —
was misread by players as the attacking piece *morphing into* the
defending piece, or vice versa. Two different pieces sharing one square
across a few frames, on a panel where each frame settle has visible weight
of its own, doesn't parse as "A defeated B." It parses as "A turned into
B," which is nonsensical in chess and immediately breaks trust in
whatever the board is showing.

**Whole-surface quality settles after every action.** Sending a full-board
CONTENT refresh after every single move, in the name of "always keeping
things crisp," was read by players as the screen "nervously redrawing
itself" — a visible, panel-wide flash after every action, whether or not
anything outside the move's own footprint had changed. It telegraphed
uncertainty ("did something go wrong? is it re-checking?") instead of
confidence. (This also cost unnecessary pixel budget — see Chapter 4 — but
the *perceptual* failure was worse than the performance cost.)

**Idle "breathing" animations.** A subtle idle-state pulse on a UI
element, intended to signal "I'm alive and waiting," was mistaken by
players for the opponent making a move. On a panel where the *only* things
that normally change are deliberate actions, any unprompted visual change
reads as significant — there is no "ambient background motion" register
on E Ink the way there is on a screen full of constantly-refreshing
pixels. Silence is the neutral state; motion is a signal, always.

**Silent opponent replies.** Having the engine simply update the board to
its new position — a recapture, say — without any preceding announcement,
was read by players as pieces *changing color* rather than as a capture
happening. Without narration or a distinguishing beat, a silent state
change on a static-feeling board doesn't communicate "an action occurred
here"; it just looks like the position was wrong a moment ago and is now
being corrected.

The common thread: every one of these failures is a case where the
*intended* meaning (motion, transformation, liveness, action) required
interpreting a sequence of frames as a narrative, and E Ink's frame-to-frame
character (see Chapter 4 — coalescing, ghosting, settle weight) actively
resists being read that way on a small, shared, incrementally-updated
surface. The fixes below all work by moving the narrative work *off* the
board.

## What worked

**Instant, crisp, single-partial moves — the calm board.** A player's move
is drawn as exactly one CONTENT partial over the move's footprint (source
square, destination square, any incidental squares like a captured piece
or a castling rook) — no intermediate frames, no walk, no flicker. The
piece is here, then, after one clean settle, it is there. This is the
opposite of "juicy," and it is the single change that made the board feel
trustworthy rather than glitchy. A calm board reads as *authoritative*: what
you see is the true state, always, with no ambiguous in-between frames to
misinterpret.

**Animation moved to full-screen cutscenes.** E Ink executes a full-screen
transition — a page turn, a scene change — flawlessly, because it's a
single deliberate CONTENT settle of the whole panel, not a flickering
sequence competing with itself for legibility. The reference app moved all
its "juice" into a dedicated **Battle Arena** screen that takes over the
whole panel for a capture: the board recedes, a full-screen duel plays
(when precomposed duel media exists for that matchup; a simpler two-panel
attacker/victim fallback otherwise), and the app returns to the calm board
afterward. The lesson isn't "no animation" — it's "animation belongs at
a *transition*, staged as its own screen, not layered on top of a
surface the user is also trying to read as ground truth."

**Pacing beats for the machine opponent.** Instead of a silent or
instant reply, the engine's move is staged as a small sequence of
deliberate beats, each with enough dwell time to be *seen*, not just
technically rendered:

1. A **dwell** — roughly 1200ms — where the board is simply shown as-is,
   giving the player a beat to register "it's the engine's turn now" and
   see the position they need to compare against.
2. A **status announcement** — text in the status bar (e.g. "THE ENGINE
   STRIKES...") that states in words what's about to happen, before it
   happens.
3. A **telegraph** — the engine's from/to squares highlighted for roughly
   900ms, showing *where* the change is about to occur before it occurs.
4. **Then** the move itself lands, as the same single-partial calm-board
   update a player move would use.

This turns a silent, ambiguous state change into a narrated sequence with
its own beginning, middle, and end — legible as "the engine thought, chose
a move, and is now making it," using time and text rather than motion to
carry the meaning.

**Narration in a status bar.** Text is nearly free, in both pixel-budget
and perceptual terms, and it removes all ambiguity that motion struggles
with. "White captures on e5" is unambiguous in a way that a two-frame
capture animation is not. Once the app committed to a status line that
narrates what just happened or is about to happen, several of the
motion-based failures above stopped needing a motion-based fix at all —
the silent-opponent-reply problem, in particular, is substantially solved
by the announcement beat above, independent of any animation.

**One earned grand animation per session.** Rather than constant motion
sprinkled everywhere, the reference app spent its entire animation budget,
narratively, on a single moment: a full death-scene cutscene played once,
at checkmate. Because it's rare — one per session, at the moment of
maximum narrative weight — it reads as an *event* worth the panel's
attention, rather than as background noise competing with a UI the player
is trying to use. Scarcity is what makes the grand animation land; the
same animation, run after every move, would have been exactly the
"nervous redrawing" failure described above.

## Generalizing the doctrine

Distilled to a rule you can apply to any e-ink app, not just a chess
engine:

- **Put stillness where the user thinks.** Any surface the user is
  reading, comparing against, or making a decision from (a board, a
  document, a list) should hold still except for deliberate, single-settle
  updates. Treat every unprompted pixel change on such a surface as a
  liability until proven otherwise.
- **Put theater at transitions.** Reserve motion, especially large or
  high-contrast motion, for moments where the screen is *changing context
  entirely* — a page turn, a scene change, a modal opening — where a
  panel-wide settle is expected and welcome rather than surprising.
- **Announce what the machine did, in words.** Anything your app or an
  opponent/agent/background process does without direct user action
  should be narrated in text, not inferred from watching pixels change.
  Text is cheap, unambiguous, and immune to every one of the coalescing
  and ghosting failure modes in Chapter 4.
- **When an animation confuses anyone, it's the choreography's fault, not
  the user's.** Every failure catalogued above was implemented correctly
  and still failed, because "technically correct frame sequence" and
  "reads as intended to a human watching an e-ink panel" are different
  problems. If a playtester misreads an animation once, don't chalk it up
  to user error and ship it anyway — the fix is almost always to remove
  the ambiguous motion and replace it with either stillness+text or a
  full-screen transition.

## Typography, as a first-class design tool

Because narration in text does so much of the doctrine's heavy lifting, it
is worth treating type sizing as deliberately as animation.

The rM2 panel is **226 DPI**. Useful reference points at that density:

- **Comfortable book text**: roughly 31–38px. This is the range for
  anything the user is meant to read at length and comfortably — status
  narration, dialogue, body copy.
- **Newsprint-density text**: roughly 15–17px. Usable for dense
  secondary information (captions, fine print, a move log) where you
  accept a slower, denser read in exchange for fitting more on screen, but
  not a good choice for anything meant to be read at a glance.

Two practical rendering paths, both proven on-device:

1. **Pre-render text as images from a PC pipeline.** If your text content
   is largely static or generated ahead of time (splash screens, title
   art, a fixed set of status phrases), render it on a desktop tool with
   full font tooling and ship it as a packed asset — the same 1-bit or
   grayscale pipeline described in Chapter 4.
2. **Rasterize on-device with `stb_truetype`.** For dynamic text (a status
   bar that narrates a machine-generated move, a move counter, anything
   whose content isn't known at build time), rasterize grayscale,
   antialiased glyphs directly into the RGB888 surface at runtime. This
   looks excellent under a CONTENT settle — the antialiasing survives the
   quality waveform faithfully — and is the only practical option when the
   text itself isn't fixed at build time.

Match your rendering path to your settle mode: grayscale antialiased text
is a CONTENT-mode asset. Don't UFAST-animate live antialiased text the way
you'd UFAST-animate a 1-bit sprite — you'll pay the ghosting cost of UFAST
without the crispness CONTENT would have given you, on content where
crispness (legibility) is the entire point.

## Preview builds lie about feel — the device is the only truth

A host-preview build — one that renders your layouts to a PNG on your
desktop, without touching real hardware — is a legitimate and valuable
tool for iterating on *layout*: positions, sizes, cropping, whether text
fits its box, whether a composition reads well as a static image. Use it
freely for that.

**Do not trust it for feel.** Every single pacing law in Chapter 4 —
coalescing, the invisible queue backup, ghosting, the UFAST/CONTENT
distinction, the megapixel ceiling — is by construction invisible in a
tool that renders instantly to a PNG with no waveform, no queue, and no
physical settle time. A preview build will happily show you a
buttery-smooth 20-frame walk animation that, on the actual panel, either
never renders past its first frame (the ~200ms coalescing law) or
degrades the whole session's responsiveness by move forty (the queue
backup law). Every failure catalogued in this chapter's first section
*compiled and rendered correctly in preview*; every one of them had to be
discovered on the physical device.

The practical workflow: iterate layout and composition fast in a
host-preview build, but treat any claim of "this animation works" or
"this reads as intended" as unverified until you've watched it happen on
an actual reMarkable 2, ideally with someone who hasn't seen the code
watching it cold. The device's panel — with its real waveform timing, real
queue behavior, and real ghosting — is the only environment where this
chapter's doctrine can actually be tested, and it is the only opinion that
counts.

---

## Traps checklist

- [ ] Does anything on your "calm" surfaces (boards, lists, documents)
      animate frame-by-frame in place, rather than updating in one clean
      settle? If so, expect it to read as flicker, not motion.
- [ ] Do two different pieces of content ever share the same screen region
      across a short animated sequence? Expect players to read that as
      "A turned into B," not "A happened, then B happened."
- [ ] Are you settling the whole surface after every minor action, "just
      to be safe"? Expect that to read as nervous redrawing, not
      thoroughness.
- [ ] Does anything animate at idle, with no user action behind it?
      Expect it to be misread as a meaningful event.
- [ ] Does a background/opponent/agent action ever change the screen
      silently, with no announcement? Expect it to be misread as an
      inconsistency rather than an action.
- [ ] Is your "juicy" animation staged as its own full-screen transition,
      separate from any surface the user is also reading as ground truth?
- [ ] Do machine-driven actions get a dwell + announce + telegraph beat
      before landing, rather than appearing instantly and silently?
- [ ] Is text carrying the narrative load your instinct says should be an
      animation? (It usually should be.)
- [ ] Is your one "grand" animation actually rare — reserved for a single
      earned moment — rather than repeated often enough to become
      background noise?
- [ ] Are you sizing text for its purpose — ~31-38px for comfortable
      reading, ~15-17px only for dense secondary text — at the panel's
      226 DPI?
- [ ] Are you matching rendering path to settle mode — grayscale AA text
      for CONTENT surfaces, 1-bit assets for UFAST-animated ones?
- [ ] Have you verified every animation and every pacing claim on the
      *physical device*, not just in a host-preview build? Preview
      renders layout; it cannot render waveform timing, queue behavior, or
      ghosting, and every failure in this chapter shipped clean from
      preview.
