#!/usr/bin/env bash
export XWIN_SPLAT_DIR="${XWIN_SPLAT_DIR:-$HOME/.local/share/xwin/splat}"
R="$(cd "$(dirname "$0")/.." && pwd)"
cmake -S "$R/mods/Versus" -B "$R/mods/Versus/_build" >/dev/null 2>&1 && cmake --build "$R/mods/Versus/_build" > /tmp/versus-build.log 2>&1 || {
  grep -E -A4 'error|undefined' /tmp/versus-build.log | sed -n 1,30p; echo "the mod did not build; nothing installed"; exit 1; }
# Build Versus and install it into both copies of the game (the games must be closed).
# AUTO=<map> versus-install.sh   also makes both join a match on that map by themselves (testing)
set -eu
S="$(cd "$(dirname "$0")" && pwd)"
R1="$HOME/.local/share/Steam/steamapps/common/HITMAN 3/Retail"
R2="$HOME/.hitman-player2/home/.local/share/Steam/steamapps/common/HITMAN 3/Retail"
"$S/build-mod.sh" Versus 2>&1 | grep -E 'error|Installed'
cp "$S/../mods/Versus/_build/Versus.dll" "$R2/mods/"
i=0
for R in "$R1" "$R2"; do i=$((i + 1))
  printf '[server]\nhost = 127.0.0.1\nport = 7777\nmap = paris\n\n[player]\nname = %s\n\n[debug]\nenabled = %s\nauto = %s\n' \
    "$([ $i = 1 ] && echo archy || echo player2)" "${DEBUG:-true}" "${AUTO:-}" > "$R/mods/versus.ini"
  rm -f "$R/versus.log" "$R/versus-crash.log"
done
