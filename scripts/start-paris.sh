#!/usr/bin/env bash
# Launch HITMAN (via game-test.sh, game left running) and navigate the menus into
# Paris - The Showstopper. Waits until the Versus mod logs "entered scene".
# Assumes a Peacock profile where Campaigns > HITMAN > The Showstopper is the
# first mission (fresh profile). Exit code 0 = in Paris.
set -u
S="$(cd "$(dirname "$0")" && pwd)"
LOG="$HOME/.local/share/Steam/steamapps/common/HITMAN 3/Retail/versus.log"
export DISPLAY=:0
key() { "$S/xkey.py" "$@" >/dev/null; }

if pgrep -x hitman3.exe >/dev/null; then
  kill -TERM "$(pgrep -x hitman3.exe)"; sleep 8
fi
before=$(wc -l < "$LOG" 2>/dev/null || echo 0)

"$S/game-test.sh" -t 13 -i 13 -k -o "$S/../test-runs/start-paris" | grep -E 'Started|FAIL|ERROR' || exit 1

key Return;  sleep 12   # title -> main menu (Peacock popup)
key Escape;  sleep 4    # close popup -> Featured tab
key Next;    sleep 3    # Page Down -> Destinations tab
key Next;    sleep 4    # Page Down -> Campaigns tab (Prologue selected)
key Right;   sleep 2    # -> HITMAN story
key Return;  sleep 6    # -> mission list, The Showstopper selected
key Return;  sleep 6    # -> mission briefing
key Down Down; sleep 2  # -> Play
key Return

for _ in $(seq 1 60); do
  if sed -n "$((before + 1)),\$p" "$LOG" 2>/dev/null | grep -q 'entered scene'; then
    # Holding Space skips the intro cutscene (set KEEP_INTRO=1 to watch it).
    [ -n "${KEEP_INTRO:-}" ] || { sleep 3; key space:2; sleep 2; }
    echo "in Paris"; exit 0
  fi
  sleep 2
done
"$S/shot.sh" start-paris-failed
echo "did not reach Paris"; exit 1
