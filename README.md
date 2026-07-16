# The rM2 Field Guide

**How to make a reMarkable 2 do things everyone says it can't: animation,
interaction, games — native, on-device, no display hacks.**

This guide exists because we spent weeks with a physical rM2, a cross
compiler, and a stopwatch, building a living newspaper, an animated
choose-your-own-adventure gamebook, and a full chess game with battle
cutscenes — all running natively on a tablet with no GPU, no display
controller chip, and officially no apps. Every law in here was paid for
with a real debugging session. The code is the cheap part now; you (or
your AI assistant) can regenerate a client from chapter 3 in an afternoon.
What you cannot regenerate is knowing that the framebuffer device lies
about its geometry, that the compositor silently eats animation frames
sent less than 200ms apart, or that the update queue backs up invisibly
until your app feels broken. That knowledge is this repo.

## What this is

- A field manual for building **native, animated, touch- and pen-driven
  apps** on the reMarkable 2 (OS 3.x) via the community
  [xovi](https://github.com/asivery) / AppLoad / qtfb stack.
- The **qtfb protocol reference**, the **e-ink pacing laws**, the **input
  calibration facts**, and the **UX doctrine** that survived contact with
  real users.
- One complete, dependency-free example app you can build with a single
  `zig cc` command and drag around your screen five minutes later.

## What this is not

- Not an official reMarkable project. Not affiliated with or endorsed by
  reMarkable AS.
- Not a framework or library (yet) — chapters over APIs, knowledge over
  glue. Copy freely.
- Not a jailbreak. The stack runs alongside the stock software; xovi is
  deliberately non-persistent and three power-button presses restore it
  after any OS update.

## The honest caveats

Installing third-party software on your tablet is unsupported by
reMarkable, may void your warranty, and every OS update will knock the
stack over (recoverably). Nothing here modifies the OS partition, but you
proceed at your own risk, on your own device, with your own judgment.

## The chapters

| # | Chapter | What it saves you |
|---|---------|-------------------|
| 1 | [The Display Nobody Drives Directly](docs/01-the-display.md) | Days of wondering why writing to fb0 does nothing |
| 2 | [The Homebrew Stack](docs/02-the-stack.md) | Understanding what xovi/AppLoad/qtfb each do, and app lifecycle traps |
| 3 | [The qtfb Protocol](docs/03-qtfb-protocol.md) | The socket, the shared memory, the messages, the window-close trick |
| 4 | [The Pacing Laws](docs/04-pacing-laws.md) | The crown jewels: why animations vanish, why apps slow down, how to keep a panel clean |
| 5 | [Reading Fingers and Pens](docs/05-input.md) | Axis calibration, gesture detection, and the queued-tap trap |
| 6 | [The Doctrine](docs/06-ux-doctrine.md) | The design philosophy that survived user testing: calm surfaces, theatrical page turns |
| 7 | [Toolchain and Deploy](docs/07-toolchain.md) | Cross-compiling with zig, previewing on your desktop, deploying over ssh |

Start with chapter 1 if you want to understand the machine; start with
[examples/hello-eink](examples/hello-eink/) if you want pixels moving today.

## Credits

The homebrew stack this guide builds on — xovi, AppLoad, qtfb, vellum —
is the work of [asivery](https://github.com/asivery) and the wider
reMarkable homebrew community ([awesome-reMarkable](https://github.com/rehackable/awesome-remarkable),
[remarkable.guide](https://remarkable.guide)). This guide documents how to
build *on* their foundations; install their tools from their repositories.
The deep end — driving the panel with no Qt at all — is charted by
[timower's rm2-stuff](https://github.com/timower/rM2-stuff) and the
authors of rm2fb.

## License

MIT. Take it, build on it, ship something that makes a tablet feel
haunted.
