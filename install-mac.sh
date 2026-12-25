#!/bin/bash
# Installs hatmen for the Mac version of HITMAN World of Assassination (Steam, Apple silicon). Run it again to update.
#   curl -fsSL https://raw.githubusercontent.com/xerneas3318/hatmen/main/install-mac.sh | bash
# The game itself is not changed. To remove hatmen, delete the two places below.
main() {
  set -e
  local to="$HOME/Library/Application Support/hatmen" start="$HOME/Applications/Play hatmen.command" temp
  [ "$(uname -s)" = Darwin ] || { echo "This is for macOS. On Windows, use Install.bat."; return 1; }
  # a Terminal running under Rosetta calls itself x86_64
  [ "$(sysctl -n hw.optional.arm64 2>/dev/null)" = 1 ] || { echo "hatmen needs a Mac with Apple silicon (M1 or newer)."; return 1; }
  if pgrep -f "Hitman WOA.app/Contents/MacOS" >/dev/null; then echo "HITMAN is running. Quit it and run this again."; return 1; fi
  temp="$(mktemp -d)"
  echo "Downloading hatmen..."
  curl -fsSL -o "$temp/hatmen.zip" "${HATMEN_ZIP:-https://github.com/xerneas3318/hatmen/releases/latest/download/hatmen-mac.zip}"
  unzip -q "$temp/hatmen.zip" -d "$temp/new"
  [ -s "$temp/new/hatmen.dylib" ] && [ -s "$temp/new/play.sh" ]
  mkdir -p "$to" "$HOME/Applications"
  cp "$temp/new/"* "$to/" # your settings (versus.ini) stay
  chmod +x "$to/play.sh" "$to/versus-bot"
  printf '#!/bin/bash\nexec bash "$HOME/Library/Application Support/hatmen/play.sh" "$@"\n' > "$start"
  chmod +x "$start"
  rm -r "$temp"
  echo "Done. Start the game with \"Play hatmen\" in the Applications folder of your home folder, then press fn + F5."
  open -R "$start" 2>/dev/null || true
}
main "$@"
