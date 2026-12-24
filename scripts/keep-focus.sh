#!/usr/bin/env bash
# Keep HITMAN in front, with the keyboard, on the given X display until it exits: keep-focus.sh :0
export DISPLAY=$1
xprop -root GAMESCOPE_FOCUSED_APP >/dev/null 2>&1 || exit 0
while pgrep -x hitman3.exe >/dev/null; do
  xprop -root GAMESCOPE_FOCUSED_APP >/dev/null 2>&1 || exit 0 # the display is gone
  xprop -root GAMESCOPECTRL_BASELAYER_APPID 2>/dev/null | grep -q '= 1659040$' ||
    xprop -root -f GAMESCOPECTRL_BASELAYER_APPID 32co -set GAMESCOPECTRL_BASELAYER_APPID 1659040
  # Steam's own window may claim the keyboard even when it is not in front
  for w in $(xprop -root GAMESCOPE_FOCUSED_WINDOW 2>/dev/null | grep -oE '[0-9]+$'); do :; done
  if ! xprop -root GAMESCOPE_FOCUSED_APP 2>/dev/null | grep -q '= 1659040$'; then
    for w in $(python3 -I "$(dirname "$0")/xwins.py" 2>/dev/null | grep 'appid=769' | cut -d' ' -f1); do
      xprop -id "$w" -f STEAM_INPUT_FOCUS 32c -set STEAM_INPUT_FOCUS 0
    done
  fi
  sleep 1
done
