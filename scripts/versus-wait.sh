#!/bin/bash
# Wait until both games have entered the match. Usage: versus-wait.sh [max seconds, default 55]
A="$HOME/.local/share/Steam/steamapps/common/HITMAN 3/Retail"
B="$HOME/.hitman-player2/home/.local/share/Steam/steamapps/common/HITMAN 3/Retail"
T="${XDG_RUNTIME_DIR:-/tmp}/versus-launched"; since=$(cat "$T")
begun() { awk -v s="$since" '/hunt begins/ && substr($0, 2, 10) + 0 >= s + 0 { f = 1 } END { exit !f }' "$1" 2>/dev/null; }
end=$((SECONDS + ${1:-55}))
while ((SECONDS < end)); do
    for d in "$A" "$B"; do
        [ "$d/versus-crash.log" -nt "$T" ] && { echo "CRASHED: $d"; exit 1; }
    done
    if begun "$A/versus.log" && begun "$B/versus.log"; then
        echo "both in the match after ${SECONDS}s"; exit 0
    fi
    sleep 0.5
done
echo "timed out"; exit 1
