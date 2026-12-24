#!/usr/bin/env bash
# Send debug commands to one player's mod: versus-cmd.sh 1|2 "ko" "body" ...
D="$HOME/.local/share"; [ "$1" = 2 ] && D="$HOME/.hitman-player2/home/.local/share"; shift
R="$D/Steam/steamapps/common/HITMAN 3/Retail"; printf '%s\n' "$@" > "$R/versus-cmd.tmp" && mv "$R/versus-cmd.tmp" "$R/versus-cmd.txt"
