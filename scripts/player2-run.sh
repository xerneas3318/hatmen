#!/usr/bin/env bash
# Run a command inside the second player's sandbox, e.g.: player2-run.sh steam -applaunch 1659040
set -eu
P=$(pgrep -f '/steam .*-gamepadui' | while read -r p; do
  [ "$(readlink /proc/$p/ns/pid)" != "$(readlink /proc/self/ns/pid)" ] && echo "$p"; done | tail -n 1)
[ -n "$P" ] || { echo "second Steam not running" >&2; exit 1; }
# the session's own environment (display, D-Bus)
mapfile -d '' -t E < <(grep -zE '^(DISPLAY|DBUS_SESSION_BUS_ADDRESS|HOME|PATH|XDG_RUNTIME_DIR|GAMESCOPE_WAYLAND_DISPLAY|USER|LANG)=' "/proc/$P/environ")
exec nsenter --user --preserve-credentials --mount --pid --ipc --net --wdns="$HOME" -t "$P" env -i "${E[@]}" PATH=/usr/bin:/bin "$@"
