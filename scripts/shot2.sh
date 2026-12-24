#!/usr/bin/env bash
# Screenshot a specific gamescope: shot2.sh <gamescope-N> <file.png>
export WAYLAND_DISPLAY=$1 GAMESCOPE_WAYLAND_DISPLAY=$1
rm -f "$2"; timeout 4 gamescopectl screenshot "$2" >/dev/null 2>&1
for _ in $(seq 1 25); do [ -s "$2" ] && break; sleep 0.1; done; sleep 0.4
