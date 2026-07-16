#!/usr/bin/env sh
# Cross-compile hello-eink.c for the rM2's armhf target.
#
# The rM2 runs armv7-a hard-float Linux; unless you already have an
# arm-linux-gnueabihf toolchain, the fastest way to get one is Zig's bundled
# clang, which cross-compiles out of the box with no separate sysroot setup:
#
#   1. Download a Zig release for your host from https://ziglang.org/download/
#      (this project has been verified against 0.16.0).
#   2. Unpack it anywhere and note the path to zig(.exe).
#   3. Run this script with `zig` on PATH, or edit the ZIG variable below to
#      point at your zig binary directly.
set -eu

ZIG="${ZIG:-zig}"

"$ZIG" cc -target arm-linux-gnueabihf -std=c11 -O2 -Wall -Wextra hello-eink.c -o hello-eink -lrt
