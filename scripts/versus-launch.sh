#!/usr/bin/env bash
# Start HITMAN on both accounts and press Enter at the title screens. Prints each copy's X display.
set -u
pgrep -x hitman3.exe >/dev/null && { echo "HITMAN is already running; close it first"; exit 1; }
S="$(cd "$(dirname "$0")" && pwd)"
R1="$HOME/.local/share/Steam/steamapps/common/HITMAN 3/Retail/versus.log"
R2="$HOME/.hitman-player2/home/.local/share/Steam/steamapps/common/HITMAN 3/Retail/versus.log"
STARTED="${XDG_RUNTIME_DIR:-/tmp}/versus-launched"; date +%s > "$STARTED"; sleep 1 # logs older than this are from an earlier run
steam -applaunch 1659040 >/dev/null 2>&1 &
"$S/player2-run.sh" steam -applaunch 1659040 >/dev/null 2>&1 &
for _ in $(seq 1 60); do [ "$R1" -nt "$STARTED" ] && [ "$R2" -nt "$STARTED" ] && break; sleep 1; done
[ "$R1" -nt "$STARTED" ] && [ "$R2" -nt "$STARTED" ] || { echo "not both started: p1=$([ "$R1" -nt "$STARTED" ] && echo ok) p2=$([ "$R2" -nt "$STARTED" ] && echo ok)"; exit 1; }
for x in /tmp/.X11-unix/X*; do
  systemctl --user stop "versus-focus-${x##*/X}" 2>/dev/null
  systemd-run -q --user --collect --unit="versus-focus-${x##*/X}" "$S/keep-focus.sh" ":${x##*/X}" 2>/dev/null
done
"$S/versus-stop-ours.py" record
echo "both running"
