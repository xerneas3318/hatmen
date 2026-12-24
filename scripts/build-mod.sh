#!/usr/bin/env bash
# Build a ZHMModSDK mod with clang-cl and install it into the game.
# Usage: scripts/build-mod.sh <ModName>   (project in mods/<ModName>)
set -euo pipefail
NAME=${1:?usage: build-mod.sh <ModName>}
M="$(cd "$(dirname "$0")/.." && pwd)/mods"
R="$HOME/.local/share/Steam/steamapps/common/HITMAN 3/Retail"
export XWIN_SPLAT_DIR="$HOME/.local/share/xwin/splat"
if [ "$NAME" = Versus ]; then # the embedded match server is linked into the mod
  (cd "$M/../versus/host" && RUSTFLAGS="-C target-feature=+crt-static" cargo build -q --release --target x86_64-pc-windows-msvc)
fi
cmake -S "$M/$NAME" -B "$M/$NAME/_build" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$M/cmake/clang-cl.cmake" \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DZHMMODSDK_DIR="$M/sdk" >/dev/null
cmake --build "$M/$NAME/_build"
cp "$M/$NAME/_build/$NAME.dll" "$R/mods/"
lower=$(printf '%s' "$NAME" | python3 -I -c 'import sys;print(sys.stdin.read().lower())')
grep -q "^\[$lower\]" "$R/mods.ini" || printf '\n[%s]\n' "$lower" >> "$R/mods.ini"
echo "Installed $NAME.dll and enabled [$lower] in mods.ini"
