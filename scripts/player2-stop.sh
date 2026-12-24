#!/usr/bin/env bash
# Stop the second Steam (and its game). Everything runs in one sandbox, which ends with its gamescope.
P=$(pgrep -f 'gamescope.*hitman-player2' || true)
[ -n "$P" ] && kill -TERM $P && echo "stopped" || echo "not running"
