#!/usr/bin/env bash
# Screenshot the focused gamescope display: scripts/shot.sh <name>  -> test-runs/shots/<name>.png
set -eu
D="$(cd "$(dirname "$0")/.." && pwd)/test-runs/shots"; mkdir -p "$D"
for s in "${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"/gamescope-[0-9]; do
  WAYLAND_DISPLAY=${s##*/} timeout 3 gamescopectl screenshot "$D/$1.png" >/dev/null 2>&1 && break
done
sleep 1.5; echo "$D/$1.png"
