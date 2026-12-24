#!/usr/bin/env bash
# Make versus/hatmen.zip from the last build: what players get.
set -eu
cd "$(dirname "$0")/.."
python3 -I - <<'P'
import zipfile
files = {"Install.bat": "Install.bat", "install.ps1": "install.ps1", "README.md": "README.md",
         "mods/Versus.dll": "mods/Versus/_build/Versus.dll", "mods/versus.ini": "versus/release/mods/versus.ini"}
with zipfile.ZipFile("versus/hatmen.zip", "w", zipfile.ZIP_DEFLATED) as z:
    for name, source in files.items():
        z.write(source, name)
print("versus/hatmen.zip:", *files)
P
