#!/usr/bin/env bash
# Screenshot both players side by side: both-shot.sh out.png
S="$(cd "$(dirname "$0")" && pwd)"; t=$(mktemp -d)
"$S/shot2.sh" gamescope-0 "$t/0.png" & "$S/shot2.sh" gamescope-1 "$t/1.png"; wait
magick "$t/0.png" "$t/1.png" -resize 960x540! +append "$1"; rm -r "$t"
