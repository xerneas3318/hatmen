#!/usr/bin/env bash
# The main account's Steam on a hidden 1920x1080 display, for streaming with Steam Remote Play.
# Steam may stream the second account's display instead of this one; keep putting that right
python3 -I "$(dirname "$(readlink -f "$0")")/fix-stream.py" watch &
exec gamescope -e --backend headless -W 1920 -H 1080 -- steam -gamepadui
