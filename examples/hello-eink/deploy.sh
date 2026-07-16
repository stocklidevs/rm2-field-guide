#!/usr/bin/env sh
# Deploy the built hello-eink binary + manifest to the device and restart
# xochitl so AppLoad picks up the new tile.
#
# Run build.sh first so ./hello-eink exists.
#
# Windows note: if you are driving this from PowerShell/cmd rather than a
# POSIX shell, `scp`/`tar` piped over ssh can behave differently than on
# Linux/macOS -- prefer running this script from Git Bash/WSL, or pipe
# through `cmd /c` explicitly if you must invoke scp from PowerShell, since
# PowerShell's own pipe semantics can mangle binary tar streams.
set -eu

HOST="${HOST:-remarkable-wifi}"
REMOTE_DIR="/home/root/xovi/exthome/appload/hello-eink"

if [ ! -f hello-eink ]; then
    echo "hello-eink binary not found; run ./build.sh first" >&2
    exit 1
fi

ssh "$HOST" "mkdir -p '$REMOTE_DIR'"
scp hello-eink external.manifest.json "$HOST:$REMOTE_DIR/"
ssh "$HOST" "chmod 755 '$REMOTE_DIR/hello-eink'; systemctl restart xochitl"

echo "deployed to $HOST:$REMOTE_DIR -- look for the 'Hello E-Ink' tile after xochitl restarts"
