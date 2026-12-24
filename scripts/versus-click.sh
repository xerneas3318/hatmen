#!/usr/bin/env bash
# Click in a player's game at a point given in per mille of the screen: versus-click.sh 1|2 x y [x y ...]
S="$(cd "$(dirname "$0")" && pwd)"; export DISPLAY="$("$S/versus-display.py" "$1")"; shift
read -r W H < <(python3 -I -c "
import ctypes
X = ctypes.CDLL('libX11.so.6'); X.XOpenDisplay.restype = ctypes.c_void_p; d = X.XOpenDisplay(None)
for f in (X.XDisplayWidth, X.XDisplayHeight):
    f.argtypes = [ctypes.c_void_p, ctypes.c_int]
print(X.XDisplayWidth(d, 0), X.XDisplayHeight(d, 0))")
while [ $# -ge 2 ]; do
  "$S/xkey.py" "move:$(($1 * W / 1000)),$(($2 * H / 1000))" mouse1:0.12 >/dev/null; shift 2; sleep 0.7
done
