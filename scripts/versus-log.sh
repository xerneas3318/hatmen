#!/usr/bin/env bash
# Both players' logs without the periodic lines: versus-log.sh [lines]
for D in "$HOME/.local/share" "$HOME/.hitman-player2/home/.local/share"; do R="$D/Steam/steamapps/common/HITMAN 3/Retail"
  [ "$D" = "$HOME/.local/share" ] && echo "== player 1" || echo "== player 2"
  grep -vE 'diag|stray|npcs:|actor lists|loading stage|reactions' "$R/versus.log" | tail -n "${1:-15}" | cut -c1-170
  [ -e "$R/versus-crash.log" ] && { echo "!! CRASH"; sed -n 1,3p "$R/versus-crash.log"; }
done; echo "games running: $(pgrep -x hitman3.exe | wc -l)"
