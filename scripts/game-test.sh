#!/usr/bin/env bash
# Launch a Steam game inside gamescope, take timed screenshots, and report
# whether the game process stayed alive.
#
# Usage: scripts/game-test.sh [-a APPID] [-p PROCESS] [-t SECONDS] [-i INTERVAL] [-k] [-o OUTDIR]
#   -a  Steam appid                    (default 1659040, HITMAN World of Assassination)
#   -p  process name to watch          (default hitman3.exe)
#   -t  seconds to observe after start (default 90)
#   -i  seconds between screenshots    (default 15)
#   -k  keep the game running afterwards (default: close it)
#   -o  output directory               (default test-runs/<timestamp>)
#
# If Steam is already running in gamescope (e.g. on the JetKVM), the game
# launches there. Otherwise Steam is started on a headless virtual display.
# Exit code: 0 = game started and was still alive at the end, 1 = it did not.
set -u

APPID=1659040 PROC=hitman3.exe OBSERVE=90 INTERVAL=15 KEEP=0
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/test-runs/$(date +%Y%m%d-%H%M%S)"
while getopts "a:p:t:i:ko:" o; do
  case $o in
    a) APPID=$OPTARG ;; p) PROC=$OPTARG ;; t) OBSERVE=$OPTARG ;;
    i) INTERVAL=$OPTARG ;; k) KEEP=1 ;; o) OUT=$OPTARG ;;
    *) sed -n '2,15p' "$0"; exit 2 ;;
  esac
done

STEAM_LOGS="$HOME/.local/share/Steam/logs"
RUNTIME="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
mkdir -p "$OUT"
log() { printf '[%s] %s\n' "$(date +%T)" "$*" | tee -a "$OUT/result.txt"; }

find_gamescope() {
  local s d
  for s in "$RUNTIME"/gamescope-[0-9]*; do
    [[ $s == *.lock || $s == *-ei ]] && continue
    d=${s##*/}
    if WAYLAND_DISPLAY=$d timeout 3 gamescopectl >/dev/null 2>&1; then echo "$d"; return 0; fi
  done
  return 1
}

shot() {
  WAYLAND_DISPLAY=$GS gamescopectl screenshot "$OUT/$1.png" >/dev/null 2>&1
}

if pgrep -x "$PROC" >/dev/null; then
  log "ERROR: $PROC is already running; close it first."; exit 1
fi

# Make sure Steam is running inside some gamescope.
if pgrep -x steam >/dev/null && GS=$(find_gamescope); then
  log "Using running Steam on gamescope display $GS"
else
  if pgrep -x steam >/dev/null; then
    log "ERROR: Steam is running but not inside gamescope; run 'steam -shutdown' first."; exit 1
  fi
  log "Starting Steam on a headless 1920x1080 virtual display"
  before=$(wc -l < "$STEAM_LOGS/connection_log.txt" 2>/dev/null || echo 0)
  (cd ~ && nohup gamescope --backend headless -W 1920 -H 1080 -- steam -silent \
     > "$OUT/gamescope.log" 2>&1 &)
  for _ in $(seq 1 90); do
    sed -n "$((before + 1)),\$p" "$STEAM_LOGS/connection_log.txt" 2>/dev/null | grep -q 'Logged On' && break
    sleep 2
  done
  GS=$(find_gamescope) || { log "ERROR: gamescope did not come up"; exit 1; }
  sed -n "$((before + 1)),\$p" "$STEAM_LOGS/connection_log.txt" | grep -q 'Logged On' \
    || { log "ERROR: Steam did not log in (needs a sign-in on the JetKVM?)"; shot steam-login; exit 1; }
  sleep 10   # let the client settle before launching
fi

console_start=$(wc -c < "$STEAM_LOGS/console-linux.txt" 2>/dev/null || echo 0)
log "Launching appid $APPID, watching for process $PROC"
steam -applaunch "$APPID" >/dev/null 2>&1

started=0
for i in $(seq 1 120); do
  if pgrep -x "$PROC" >/dev/null; then started=1; break; fi
  sleep 1
done
if [ $started -eq 0 ]; then
  shot no-start
  log "FAIL: $PROC did not start within 120s (see no-start.png - EULA or launcher prompt?)"
  tail -c +"$((console_start + 1))" "$STEAM_LOGS/console-linux.txt" > "$OUT/steam-console.txt" 2>/dev/null
  exit 1
fi
PID=$(pgrep -x "$PROC" | sed -n 1p)
log "Started: $PROC pid $PID after ${i}s"

# gamescope may keep Steam's own window in front (e.g. under Big Picture);
# pin the game's appid as the focused base layer on every gamescope X display.
for x in /tmp/.X11-unix/X*; do
  dpy=":${x##*/X}"
  if DISPLAY=$dpy xprop -root GAMESCOPE_FOCUSED_APP >/dev/null 2>&1; then
    DISPLAY=$dpy xprop -root -f GAMESCOPECTRL_BASELAYER_APPID 32co \
      -set GAMESCOPECTRL_BASELAYER_APPID "$APPID" 2>/dev/null
  fi
done

alive=1
for ((t = INTERVAL; t <= OBSERVE; t += INTERVAL)); do
  sleep "$INTERVAL"
  if ! kill -0 "$PID" 2>/dev/null; then
    alive=0; shot "exited-at-${t}s"; log "FAIL: $PROC exited/crashed before ${t}s"; break
  fi
  shot "t$(printf '%03d' "$t")s"
  log "t=${t}s alive, screenshot t$(printf '%03d' "$t")s.png"
done

tail -c +"$((console_start + 1))" "$STEAM_LOGS/console-linux.txt" > "$OUT/steam-console.txt" 2>/dev/null
grep -iE 'crash|fault|exception|minidump' "$OUT/steam-console.txt" > "$OUT/suspicious-lines.txt" 2>/dev/null

clear_focus() {
  for x in /tmp/.X11-unix/X*; do
    DISPLAY=":${x##*/X}" xprop -root -remove GAMESCOPECTRL_BASELAYER_APPID 2>/dev/null
  done
}

if [ $alive -eq 1 ] && [ $KEEP -eq 0 ]; then
  clear_focus
  log "Closing $PROC"
  kill -TERM "$PID" 2>/dev/null
  for _ in $(seq 1 20); do kill -0 "$PID" 2>/dev/null || break; sleep 1; done
  kill -0 "$PID" 2>/dev/null && kill -KILL "$PID"
fi

if [ $alive -eq 1 ]; then log "PASS: $PROC ran for ${OBSERVE}s"; else log "Result: FAIL"; fi
log "Output: $OUT"
[ $alive -eq 1 ]
