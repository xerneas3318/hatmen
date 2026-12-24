#!/usr/bin/env bash
# Run a second, fully separate Steam (for the second account) next to the normal one.
#   scripts/player2.sh            on a hidden 1920x1080 virtual display
#   scripts/player2.sh --window   as a window on the first Steam's display (JetKVM), to sign in
#   scripts/player2.sh --screen   on the real screen: run this from a text console (e.g. tty3 on
#                                 the JetKVM). Needed once, to sign in.
# Its home is ~/.hitman-player2/home; it never sees the first account's files, IPC or D-Bus session.
set -eu
P2="$HOME/.hitman-player2"
mkdir -p "$P2/home" "$P2/tmp" /tmp/.X11-unix
exec 9> "$P2/lock"
flock -n 9 || { echo "The second Steam is already running. Stop it first: scripts/player2-stop.sh" >&2; exit 1; }
# Steam talks to its games over a fixed local port (57343), so each Steam needs its own network.
# The match server (7777) and Peacock (8000) on this PC stay reachable at 127.0.0.1.
command -v pasta >/dev/null || { echo "Missing: sudo pacman -S passt" >&2; exit 1; }
SANDBOX=(pasta --config-net -t none -u none -T 7777,8000 -U none -- bwrap --die-with-parent --unshare-user --uid "$(id -u)" --gid "$(id -g)" --dev-bind / /
  --bind "$P2/home" "$HOME"
  --bind "$P2/tmp" /tmp --bind /tmp/.X11-unix /tmp/.X11-unix
  --tmpfs /dev/shm --unshare-pid --unshare-ipc --proc /proc
  --chdir "$HOME"
  dbus-run-session --)
if [ "${1:-}" = --window ]; then   # as a window on the first Steam's display (what the JetKVM shows)
  export DISPLAY=:0; unset WAYLAND_DISPLAY GAMESCOPE_WAYLAND_DISPLAY
  exec gamescope --backend sdl -W 1920 -H 1080 -f -- "${SANDBOX[@]}" steam -gamepadui
fi
if [ "${1:-}" = --screen ]; then
  exec gamescope -e -W 1920 -H 1080 -- "${SANDBOX[@]}" steam -gamepadui
fi
exec gamescope --backend headless -W 1920 -H 1080 -- "${SANDBOX[@]}" steam -gamepadui
