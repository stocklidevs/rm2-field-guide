# Chapter 5: Reading Fingers and Pens

qtfb forwards input events to your app as part of its client protocol, and
on paper this should be enough: subscribe, get told about taps. In
practice, forwarded touch messages on the reMarkable 2 are not reliable —
events go missing, arrive out of order relative to what actually happened
on the panel, or simply don't show up under load. Every app in the
reference stack (a Trello-style board app, a chess app, others) abandoned
the forwarded protocol and reads `/dev/input/eventN` directly via evdev
instead. This chapter is the evdev playbook: how to find the right
devices, how to interpret their coordinate spaces, and the single
input-handling law that will bite you hardest if you don't design for it
up front.

## Finding the touch device

The rM2 exposes several `/dev/input/eventN` nodes. You want the
multitouch panel, not the pen digitizer, not any other input node on the
system. Don't hardcode a device number — enumerate and match by name:

```c
static int open_touch(void) {
    char path[32], name[96];
    for (int i = 0; i < 6; ++i) {
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        name[0] = '\0';
        ioctl(fd, EVIOCGNAME(sizeof(name)), name);
        if (strstr(name, "_mt") != NULL || strstr(name, "cyttsp") != NULL ||
            strstr(name, "ouch") != NULL) {
            return fd;   /* found it */
        }
        close(fd);
    }
    return -1;   /* no touch device -- disable gestures, don't crash */
}
```

`EVIOCGNAME` on the multitouch panel typically reports a name containing
`_mt` or `cyttsp` (the controller family used on rM2 hardware); matching
loosely on either substring (plus a generic `"ouch"` fallback) is more
robust across firmware revisions than hardcoding one exact string. Open
non-blocking (`O_NONBLOCK`) — you will be polling this in your main loop
alongside rendering, not blocking on it.

**Always handle the not-found case.** If enumeration fails to find a touch
device, log a warning and disable gesture handling rather than crashing or
retrying forever — a device with a different kernel/firmware combination
than the one you tested on is not hypothetical in a homebrew ecosystem.

## Touch coordinate space

The panel reports absolute multitouch coordinates via `ABS_MT_POSITION_X`
and `ABS_MT_POSITION_Y`, ranging roughly:

- `ABS_MT_POSITION_X`: 0–1403
- `ABS_MT_POSITION_Y`: 0–1871

These map 1:1 to the 1404×1872 portrait screen — no scaling arithmetic
needed — **but with a wrinkle**: Y is mirrored, X is not.

```
screen_x = raw_x
screen_y = 1871 - raw_y
```

This asymmetry is not documented anywhere obvious and is easy to get
backwards (it is equally easy to assume *both* axes are mirrored, or
*neither*, and both wrong assumptions produce a cursor that's off by a
consistent, confusing amount rather than obviously broken). **Do not trust
a formula you copied from a blog post, including this one, without
calibrating on your own unit**: log raw `(x, y)` pairs as you tap, draw a
marker where your code thinks the finger landed, and adjust until the
marker tracks your actual fingertip across all four corners and the
center. Panel revisions and calibration data can differ unit to unit.

Track two more fields per contact:

- **`ABS_MT_TRACKING_ID`** — a per-contact ID that goes to `-1` when that
  contact lifts. This is your primary lift signal for multitouch-aware
  code.
- **`BTN_TOUCH`** — a simpler single-contact key event, `value == 0` on
  release. Cheaper to check when you only care about "is anything touching
  the glass right now," which is most single-finger UI.

```c
/* True the first time a finger lifts since the last call. */
static int poll_finger_lift(int touch_fd) {
    struct input_event ev;
    int lifted = 0;
    while (touch_fd >= 0 &&
           read(touch_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if ((ev.type == EV_KEY && ev.code == BTN_TOUCH && ev.value == 0) ||
            (ev.type == EV_ABS && ev.code == ABS_MT_TRACKING_ID && ev.value < 0)) {
            lifted = 1;
        }
    }
    return lifted;
}
```

**Decide gestures on lift, not on initial contact.** A tap and a swipe
start identically — finger goes down at `(x, y)`. You cannot tell them
apart until the finger moves or lifts. Buffer the down position, track
movement while the contact is live, and classify the gesture only when
`BTN_TOUCH`/`ABS_MT_TRACKING_ID` signals a lift:

- Small total displacement between down and lift → tap.
- Displacement past a threshold (tune on-device; a few dozen pixels is a
  reasonable starting point given the coordinate ranges above) → swipe, in
  the direction of dominant axis movement.

Add a **quiet-timeout fallback** — if no lift event arrives within roughly
400ms of the last event on a contact (a stuck sensor read, a dropped
event, a finger that's just resting), treat the contact as ended and
process whatever gesture the buffered motion implies rather than hanging
the input loop waiting for an event that isn't coming. Evdev delivery on
this hardware is not always complete; design your state machine to
recover from a missing event rather than assuming every down has a
matching up.

## The queued-tap trap

This is the single most consequential input law in this guide, and it is
not a coordinate-math problem — it's a *timing* problem that only shows up
once your app has both animation (Chapter 4) and touch handling, which is
to say, almost immediately.

**The law:** the kernel's evdev queue keeps accumulating touch events
while your app is busy doing anything else — rendering an animation,
running a blocking computation, waiting on a subprocess. Nothing stops the
user from tapping the glass again during that time, and nothing stops the
panel from queueing that tap. When your app finally gets back to polling
input, those *stale* taps are sitting in the queue, indistinguishable from
a fresh tap — except they were aimed at whatever was on screen *when the
user tapped*, not at whatever is on screen *now*.

**War story 1 — the double page-turn.** A reader app processed a tap to
turn the page, then spent a couple hundred milliseconds rendering the
transition. If the user tapped again during that render — plausible,
since the panel gave no immediate feedback — that second tap sat queued.
The instant the render finished and the app polled input again, it
consumed the stale tap and turned the page a *second* time, skipping
content the user never saw. The user experienced this as "sometimes it
skips a page for no reason."

**War story 2 — the cutscene that skipped itself at frame zero.** In the
reference chess app, entering the full-screen Battle Arena cutscene was
triggered by the player's own move-tap. If the arena's input loop started
polling touch immediately, it would find that *same triggering tap* still
sitting in the queue — the tap hadn't been consumed before the transition
began — and interpret it as "skip the cutscene," instantly. The animation
that was supposed to be the theatrical payoff for a capture would flash
onto the screen and vanish in the same frame it appeared, because the
input event that caused it to *start* was still available to be read as
the event that told it to *end*.

**The cure:** flush the evdev queue at two mandatory points:

1. **After every blocking action.** Anything that takes your app away from
   the input-polling loop for a non-trivial duration — a render, a
   subprocess call, a sleep — should drain and discard any queued input
   events before resuming normal polling. Read the fd in a loop until it
   returns nothing (it's non-blocking; a loop that reads until `EAGAIN`/no
   data is cheap and correct), and throw the results away.
2. **At every screen transition.** The moment you switch context — opening
   a cutscene, returning from one, changing screens — flush before you
   start listening for input in the new context. The event that caused
   the transition belongs to the *old* screen; it must never be allowed to
   act as input to the *new* one, even if the coordinates or timing would
   otherwise make it look valid.

Put a flush call at the entry point of every screen/mode, not just the
ones where you've already been bitten. The two war stories above were
different screens in the same app, discovered independently, because "add
a flush here" doesn't generalize to "add a flush everywhere" unless you
make it a structural rule: **only fresh input — input that arrived after
the current screen started polling — may cause an action.** Anything
queued before that boundary is noise, no matter how legitimate it looked
when it was generated.

## Reading the pen

The rM2's Wacom EMR digitizer is a **separate physical device** from the
touch panel, enumerated as its own evdev node. Find it the same way you
found the touch device — enumerate and match by name, this time looking
for `"Wacom"` in the `EVIOCGNAME` result.

The pen's coordinate space is a different size than touch, uses different
axis codes conceptually (still `ABS_X`/`ABS_Y`, but on the digitizer, not
`ABS_MT_POSITION_*`), and — critically — is **rotated relative to the
portrait screen orientation**, not just offset or scaled:

- `ABS_X`: 0–20966 (the digitizer's long axis)
- `ABS_Y`: 0–15725 (the digitizer's short axis)

Because the digitizer is physically rotated relative to the portrait
panel, the long axis maps to screen Y and the short axis maps to screen X
— the opposite pairing you'd guess by name. A starting transform (verify
and adjust on your own unit before trusting it, exactly as with touch):

```
screen_x = raw_y * 1404 / 15726
screen_y = 1872 - raw_x * 1872 / 20967
```

Treat this as a calibration starting point, not a constant to hardcode
blindly — confirm it the same way you confirmed the touch mapping: log raw
values, draw where you think the nib is, adjust until it tracks.

Contact state comes from `BTN_TOUCH` on the pen device (`value == 1` while
the nib is pressed to the glass) — the same key code as touch's release
signal, but on a different fd, for a different physical sensor, so there
is no collision.

**Live inking recipe:** as `ABS_X`/`ABS_Y` events arrive while `BTN_TOUCH`
is down, draw short line segments between consecutive sampled points using
a **UFAST** partial update over just the new segment's bounding box — this
is the "motion" case from Chapter 4, and a pen stroke is exactly the kind
of small, localized, high-frequency update UFAST is good at. On pen lift
(`BTN_TOUCH` value 0), send one **CONTENT** settle over the full stroke's
bounding box, exactly the footprint-settle pattern from Chapter 4's queue
law — a stroke you never settle will look ghosted and, across a drawing
session, will contribute to the same invisible queue backup Chapter 4
describes.

## Pen and finger don't conflict — treat them as independent streams

Because the pen and the touch panel are genuinely separate hardware with
separate evdev nodes, there is no ambiguity to resolve in software about
"was that a finger or a pen." Poll both fds in your main loop; route pen
events to drawing/inking logic and touch events to UI/navigation logic. A
natural split — pen for content creation, finger for chrome and
navigation — falls out of the hardware split for free, and matches how
users already expect a stylus-plus-touch device to behave.

Do apply the same queued-tap discipline (previous section) to *both*
streams independently: a stale queued pen sample after a blocking render
is just as capable of drawing an unwanted stroke as a stale queued tap is
of triggering an unwanted action.

---

## Traps checklist

- [ ] Do you enumerate `/dev/input/event0..5` and match by `EVIOCGNAME`
      substring, instead of hardcoding a device number?
- [ ] Do you handle "no matching device found" by disabling that input
      mode, not by crashing?
- [ ] Have you calibrated the touch mapping on your own physical unit —
      confirmed Y is mirrored (`1871 - raw_y`) and X is not — rather than
      trusting a formula from documentation?
- [ ] Do you classify tap-vs-swipe on **lift**, not on initial contact?
- [ ] Do you have a ~400ms quiet-timeout fallback for contacts that never
      deliver a clean lift event?
- [ ] Do you flush the evdev queue after every blocking action (render,
      subprocess, sleep)?
- [ ] Do you flush the evdev queue at the entry to every screen/mode
      transition — including ones triggered by the very tap you're about
      to start polling for?
- [ ] Is your rule "only input that arrived after this screen started
      polling may act," applied structurally, not screen-by-screen as bugs
      are found?
- [ ] Do you open the Wacom digitizer as a separate device by name, not
      assume it shares a node with touch?
- [ ] Have you calibrated the pen's rotated axis mapping on-device rather
      than trusting the starting formula verbatim?
- [ ] Does live inking use UFAST per-segment during the stroke and one
      CONTENT settle over the full bounding box on lift?
- [ ] Does the same queued-input discipline apply to the pen stream, not
      just touch?
